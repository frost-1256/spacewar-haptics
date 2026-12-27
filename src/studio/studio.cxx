// SPDX-License-Identifier: MIT
//
// EpiHapticsStudio.exe: window, notification area, files, input of the whole session, and the two
// threads for the driver and for the music. Window and tray work as in EpiGlyph Studio.
//   --tray       start in the notification area
//   --software   draw without the GPU
//   --data DIR   keep settings.json there, not in %APPDATA%\EpiHapticsStudio.
//                Autostart then goes to a private registry file in DIR, never to HKCU
//   --autostart on|off   start with Windows; changes only that and opens no window.
//                Exit code 0: done, 1: refused, 2: wrong usage
#include "view.hxx"
#include "driver_device.hxx"
#include "audio_capture.hxx"
#include "autostart.hxx"
#include "music_hits.hxx"
#include "raw_input.hxx"
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>
#include <condition_variable>
#include <fstream>
#include <sstream>

using namespace epi::studio;

namespace {

constexpr wchar_t kClassName[] = L"EpiHapticsStudioWindow";
constexpr UINT WM_TRAY = WM_APP + 1, WM_SHOW_AGAIN = WM_APP + 2,
               WM_DRAWN = WM_APP + 4;   // answers with the number of pictures drawn without an error, for studio_app_test.py
constexpr UINT WM_HIDE_TO_TRAY = WM_APP + 5,    // wParam 1: always, 0: only if the window is still minimized
               WM_TRAY_STATE = WM_APP + 6;      // answers with kState bits, for studio_app_test.py
constexpr LRESULT kStateWanted = 1, kStateIcon = 2, kStateAutostart = 4, kStateEnabled = 8;
constexpr UINT_PTR kFrameTimer = 1, kSaveTimer = 2, kTrayTimer = 3;
constexpr UINT kMenuOpen = 100, kMenuEnabled = 101, kMenuExit = 102, kMenuTouch = 110, kMenuKeys = 111, kMenuMusic = 112;

double Now()
{
    LARGE_INTEGER frequency, counter;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&counter);
    return static_cast<double>(counter.QuadPart) / static_cast<double>(frequency.QuadPart);
}

// ---------------------------------------------------------------------------------------
// The thread that talks to the driver. A play request can take 20 ms, too long for the window.
// It sleeps as long as nothing is to be played and nobody looks.
// ---------------------------------------------------------------------------------------
class Output {
public:
    DriverDevice Device;

    void Start(HWND window)
    {
        Device.SetWindow(window);
        thread_ = std::thread([this] { Run(); });
    }
    void Stop()
    {
        { const std::lock_guard<std::mutex> lock(mutex_); quit_ = true; }
        wake_.notify_one();
        if (thread_.joinable()) thread_.join();
    }
    void Play(Hit hit)
    {
        hit.At = Now();
        { const std::lock_guard<std::mutex> lock(mutex_); mail_.Put(hit); }
        wake_.notify_one();
    }
    void SetVisible(bool visible)
    {
        { const std::lock_guard<std::mutex> lock(mutex_); if (visible_ == visible) return; visible_ = visible; }
        wake_.notify_one();
    }
    Snapshot Read()
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return snapshot_;
    }

private:
    void Run()
    {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
        Player player(Device);
        std::unique_lock<std::mutex> lock(mutex_);
        while (!quit_) {
            Hit hit;
            const bool full = mail_.Take(&hit), visible = visible_;
            lock.unlock();
            if (full) player.Play(hit, Now());
            else player.Idle(visible, Now());
            const Snapshot now = player.State(Now());
            lock.lock();
            snapshot_ = now;
            if (quit_ || mail_.Full()) continue;
            if (visible_) (void)wake_.wait_for(lock, std::chrono::milliseconds(60));
            else if (now.Connected) wake_.wait(lock);
            else (void)wake_.wait_for(lock, std::chrono::seconds(5));       // so that the driver is open for the first touch
        }
        lock.unlock();
        Device.Close();
    }

    std::thread thread_;
    std::mutex mutex_;                          // everything below
    std::condition_variable wake_;
    Mailbox mail_;
    Snapshot snapshot_;
    bool quit_ = false, visible_ = true;
};

// The music: runs on the thread of the capture.
class Music {
public:
    AudioAnalyzer Analyzer;
    AudioCapture Audio{Analyzer, [this](float dt) { Frame(dt); }};

    explicit Music(Output& output) : output_(output) {}
    void Send(const Settings& settings)
    {
        { const std::lock_guard<std::mutex> lock(mutex_); settings_ = settings; }
        Audio.Want(settings.Enabled && settings.Music.On);
    }
    AudioFeatures Read()
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        return settings_.Enabled && settings_.Music.On ? features_ : AudioFeatures{};
    }

private:
    void Frame(float dt)
    {
        const AudioFeatures features = Analyzer.Analyze(AnalyzerSettings{}, dt);
        std::optional<Hit> hit;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            features_ = features;
            hit = hits_.Step(settings_, features, dt);
            if (!settings_.Enabled || !settings_.Music.On) hit.reset();     // switched off a moment ago
        }
        if (hit) output_.Play(*hit);
    }

    Output& output_;
    std::mutex mutex_;                          // everything below
    Settings settings_;
    AudioFeatures features_;
    MusicHits hits_;
};

// ---------------------------------------------------------------------------------------
// Files
// ---------------------------------------------------------------------------------------
std::wstring DataFolder()
{
    PWSTR path = nullptr;
    std::wstring folder;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_CREATE, nullptr, &path))) folder = std::wstring(path) + L"\\EpiHapticsStudio";
    CoTaskMemFree(path);
    if (!folder.empty()) CreateDirectoryW(folder.c_str(), nullptr);
    return folder;
}
bool ReadFileText(const std::wstring& path, std::string* text)
{
    std::ifstream file(path.c_str(), std::ios::binary | std::ios::ate);
    if (!file || file.tellg() > 8 * 1024 * 1024) return false;
    file.seekg(0);
    std::stringstream content;
    content << file.rdbuf();
    *text = content.str();
    return true;
}
// First to a new file: a crash does not leave half a file behind.
bool WriteFileText(const std::wstring& path, const std::string& text)
{
    const std::wstring part = path + L".tmp";
    {
        std::ofstream file(part.c_str(), std::ios::binary | std::ios::trunc);
        file << text;
        file.close();
        if (!file) return false;
    }
    if (MoveFileExW(part.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    DeleteFileW(part.c_str());
    return false;
}

Autostart MakeAutostart(const std::wstring& data) { return Autostart(ProgramPath(), data.empty() ? std::wstring() : data + L"\\autostart.hive"); }

// ---------------------------------------------------------------------------------------
// Window
// ---------------------------------------------------------------------------------------
class App {
public:
    int Run(HINSTANCE instance, bool tray, bool software, const std::wstring& data)
    {
        instance_ = instance;
        software_ = software;
        view_.SystemJapanese = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_JAPANESE;
        folder_ = data.empty() ? DataFolder() : data;
        autostart_ = MakeAutostart(data);
        view_.AutoStart = autostart_.Enabled();
        std::string text;
        if (ReadFileText(folder_ + L"\\settings.json", &text)) (void)LoadJson(text, &settings_);

        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_.GetAddressOf())) ||
            FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(write_.GetAddressOf())))) return 1;
        gui_.Write = write_.Get();
        EnableMouseInPointer(TRUE);

        WNDCLASSEXW windowClass = {sizeof(windowClass)};
        windowClass.lpfnWndProc = Procedure;
        windowClass.hInstance = instance;
        windowClass.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.lpszClassName = kClassName;
        if (!RegisterClassExW(&windowClass)) return 1;
        taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");

        RECT work = {};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        const float scale = static_cast<float>(GetDpiForSystem()) / 96;
        const int workWidth = work.right - work.left, workHeight = work.bottom - work.top;
        const int width = std::min(workWidth, static_cast<int>(940 * scale)), height = std::min(workHeight, static_cast<int>(800 * scale));
        window_ = CreateWindowExW(0, kClassName, L"EpiHaptics Studio", WS_OVERLAPPEDWINDOW, work.left + (workWidth - width) / 2, work.top + (workHeight - height) / 2, width, height,
                                  nullptr, nullptr, instance, this);
        if (!window_) return 1;
        const BOOL dark = TRUE;
        (void)DwmSetWindowAttribute(window_, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));

        output_.Start(window_);
        music_.Audio.Start();
        ApplySettings();
        firstShow_ = width >= workWidth || height >= workHeight ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
        if (tray) Hide();
        else { ShowWindow(window_, firstShow_ == SW_SHOWMAXIMIZED ? SW_SHOWMAXIMIZED : SW_SHOWDEFAULT); firstShow_ = 0; }
        MSG message;
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        Shutdown();
        return 0;
    }

private:
    static LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == WM_NCCREATE) SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
        App* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        return app ? app->Handle(window, message, wParam, lParam) : DefWindowProcW(window, message, wParam, lParam);
    }
    const wchar_t* L(const wchar_t* english, const wchar_t* japanese) const
    {
        return settings_.App.Language == 2 || (settings_.App.Language == 0 && view_.SystemJapanese) ? japanese : english;
    }
    float Scale() const { return static_cast<float>(GetDpiForWindow(window_)) / 96; }

    LRESULT Handle(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == taskbarCreated_ && taskbarCreated_ != 0) { if (wantTray_) AddTrayIcon(); return 0; }
        switch (message) {
        case WM_PAINT: {
            PAINTSTRUCT paint;
            BeginPaint(window, &paint);
            Paint();
            EndPaint(window, &paint);
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_SHOWWINDOW: if (wParam) SetVisible(true); break;
        case WM_SIZE:
            if (wParam == SIZE_MINIMIZED) {
                // Hiding right here would race with the animation of the shell.
                SetVisible(false);
                if (settings_.App.Tray) PostMessageW(window, WM_HIDE_TO_TRAY, 0, 0);
                return 0;
            }
            SetVisible(IsWindowVisible(window) != FALSE);
            if (target_ && FAILED(target_->Resize(D2D1::SizeU(LOWORD(lParam), HIWORD(lParam))))) DropTarget();
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        case WM_DPICHANGED: {
            const RECT* r = reinterpret_cast<const RECT*>(lParam);
            DropTarget();
            SetWindowPos(window, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_GETMINMAXINFO: {
            const float scale = static_cast<float>(GetDpiForWindow(window)) / 96;
            reinterpret_cast<MINMAXINFO*>(lParam)->ptMinTrackSize = {static_cast<LONG>(340 * scale), static_cast<LONG>(480 * scale)};
            return 0;
        }
        case WM_TIMER:
            if (wParam == kFrameTimer) Tick();
            if (wParam == kTrayTimer) { if (wantTray_) AddTrayIcon(); else KillTimer(window, kTrayTimer); }
            if (wParam == kSaveTimer) { KillTimer(window, kSaveTimer); SaveSettings(); }
            return 0;

        case WM_POINTERDOWN: SetFocus(window); Pointer(Event::Kind::Down, wParam, lParam); return 0;
        case WM_POINTERUPDATE: Pointer(Event::Kind::Move, wParam, lParam); return 0;
        case WM_POINTERUP: Pointer(IS_POINTER_CANCELED_WPARAM(wParam) ? Event::Kind::Cancel : Event::Kind::Up, wParam, lParam); return 0;
        case WM_POINTERCAPTURECHANGED: Pointer(Event::Kind::Cancel, wParam, lParam); return 0;
        case WM_POINTERLEAVE: if (!pressed_) { Event e; e.What = Event::Kind::Move; e.X = e.Y = -1e6f; Input(e); } break;
        case WM_POINTERWHEEL: Pointer(Event::Kind::Wheel, wParam, lParam); return 0;
        case WM_KEYDOWN:
            if (wParam >= VK_PRIOR && wParam <= VK_DOWN) { Event e; e.What = Event::Kind::Key; e.Code = static_cast<uint32_t>(wParam); Input(e); return 0; }
            break;
        case WM_CHAR: { Event e; e.What = Event::Kind::Char; e.Code = static_cast<uint32_t>(wParam); Input(e); return 0; }

        case WM_INPUT: {
            const std::optional<Hit> hit = input_.Read(reinterpret_cast<HRAWINPUT>(lParam), settings_, Now());
            // On the pads of the tester only the pad itself is felt.
            const bool pads = view_.CurrentPage() == View::kTester && GetForegroundWindow() == window && !IsIconic(window) && IsWindowVisible(window);
            if (hit && !pads) output_.Play(*hit);
            break;                              // DefWindowProc() frees it
        }
        case WM_INPUT_DEVICE_CHANGE: if (wParam == GIDC_REMOVAL) input_.Forget(reinterpret_cast<HANDLE>(lParam)); return 0;
        case WM_TRAY:
            switch (LOWORD(lParam)) {
            case NIN_SELECT: case NIN_KEYSELECT: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK: if (wantTray_) Show(); break;
            case WM_CONTEXTMENU: case WM_RBUTTONUP: Menu(trayVersion4_ ? POINT{GET_X_LPARAM(wParam), GET_Y_LPARAM(wParam)} : POINT{}); break;
            default: break;
            }
            return 0;
        case WM_CLOSE:                          // X. Exit goes straight to DestroyWindow()
            if (!settings_.App.Tray) break;
            Hide();
            return 0;
        case WM_SYSCOMMAND:
            if ((wParam & 0xFFF0) != SC_MINIMIZE || !settings_.App.Tray) break;
            Hide();
            return 0;
        case WM_HIDE_TO_TRAY: if (wParam != 0 || IsIconic(window)) Hide(); return 0;
        case WM_TRAY_STATE: return (wantTray_ ? kStateWanted : 0) | (inTray_ ? kStateIcon : 0) | (autostart_.Enabled() ? kStateAutostart : 0) | (settings_.Enabled ? kStateEnabled : 0);
        case WM_ACTIVATE: if (LOWORD(wParam) != WA_INACTIVE) ReadAutostart(); break;    // Windows may have changed it
        case WM_SHOW_AGAIN: Show(); return 1;
        case WM_DRAWN: return drawn_;
        case WM_COMMAND: Command(LOWORD(wParam)); return 0;
        case WM_DEVICECHANGE:
            if (wParam == DBT_DEVICEQUERYREMOVE || wParam == DBT_DEVICEREMOVEPENDING || wParam == DBT_DEVICEREMOVECOMPLETE) {
                const DEV_BROADCAST_HDR* header = reinterpret_cast<const DEV_BROADCAST_HDR*>(lParam);
                if (header && header->dbch_devicetype == DBT_DEVTYP_HANDLE) output_.Device.OnQueryRemove();
            }
            return TRUE;
        case WM_ENDSESSION: if (wParam) Shutdown(); return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
        default: break;
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }

    // --- Drawing --------------------------------------------------------------------------
    void DropTarget()
    {
        gui_.ForgetTarget();
        target_.Reset();
    }
    void Paint()
    {
        RECT client;
        GetClientRect(window_, &client);
        if (client.right <= 0 || client.bottom <= 0) return;
        const float dpi = static_cast<float>(GetDpiForWindow(window_));
        if (!target_) {
            const auto size = D2D1::SizeU(static_cast<UINT32>(client.right), static_cast<UINT32>(client.bottom));
            auto create = [&](D2D1_RENDER_TARGET_TYPE type) {
                return d2d_->CreateHwndRenderTarget(D2D1::RenderTargetProperties(type, D2D1::PixelFormat(), dpi, dpi), D2D1::HwndRenderTargetProperties(window_, size), &target_);
            };
            if (FAILED(create(software_ ? D2D1_RENDER_TARGET_TYPE_SOFTWARE : D2D1_RENDER_TARGET_TYPE_DEFAULT))) {
                software_ = true;
                if (FAILED(create(D2D1_RENDER_TARGET_TYPE_SOFTWARE))) return;
            }
        }
        target_->BeginDraw();
        RunView(target_.Get(), {});
        const HRESULT hr = target_->EndDraw();
        if (FAILED(hr)) {
            DropTarget();
            // A graphics driver that fails again and again: go on without it.
            if (++drawFailures_ >= 3) software_ = true;
        } else {
            drawFailures_ = 0;
            ++drawn_;
        }
    }
    void RunView(ID2D1RenderTarget* target, const Event& event)
    {
        RECT client;
        GetClientRect(window_, &client);
        const float scale = Scale();
        snapshot_ = output_.Read();
        view_.Audio = music_.Read();
        view_.AccessDenied = !snapshot_.Connected && output_.Device.Refused();
        if (view_.CurrentPage() == View::kMusic) view_.AudioText = AudioText();
        const Requests r = view_.Run(gui_, target, event, Now(), static_cast<float>(client.right) / scale, static_cast<float>(client.bottom) / scale, &settings_, snapshot_);
        if (r.Play) output_.Play(*r.Play);
        if (r.Changed) SettingsChanged();
        if (r.AutoStart) {
            const LSTATUS status = autostart_.Set(view_.AutoStart);
            ReadAutostart();
            view_.AutoStartFailed = status != ERROR_SUCCESS;
        }
        if (r.Hide) PostMessageW(window_, WM_HIDE_TO_TRAY, 1, 0);
        if (r.Exit) PostMessageW(window_, WM_COMMAND, kMenuExit, 0);
        if (r.Changed) InvalidateRect(window_, nullptr, FALSE);
    }
    void ReadAutostart()
    {
        view_.AutoStart = autostart_.Enabled();
        view_.AutoStartFailed = false;
        InvalidateRect(window_, nullptr, FALSE);
    }
    void SettingsChanged()
    {
        ApplySettings();
        SetTimer(window_, kSaveTimer, 1500, nullptr);
    }
    void ApplySettings()
    {
        view_.InputFailed = !input_.Apply(window_, settings_);
        music_.Send(settings_);
    }
    void Input(const Event& event)
    {
        RunView(nullptr, event);
        InvalidateRect(window_, nullptr, FALSE);
    }
    void Tick()
    {
        const Snapshot now = output_.Read();
        const bool moved = now.Hits != snapshot_.Hits || now.Connected != snapshot_.Connected || now.LastResult != snapshot_.LastResult || now.Heat != snapshot_.Heat || now.Skipped != snapshot_.Skipped ||
                           now.Status.Plays != snapshot_.Status.Plays || now.Status.Playing != snapshot_.Status.Playing || now.Status.Blocked != snapshot_.Status.Blocked || now.Status.BusErrors != snapshot_.Status.BusErrors;
        const bool listening = view_.CurrentPage() == View::kMusic && settings_.Enabled && settings_.Music.On;
        if (moved || listening || view_.Moving(Now()) || gui_.WantsTicks()) InvalidateRect(window_, nullptr, FALSE);
    }
    void Pointer(Event::Kind kind, WPARAM wParam, LPARAM lParam)
    {
        const UINT32 id = GET_POINTERID_WPARAM(wParam);
        if (kind == Event::Kind::Down) { if (pressed_) return; pressed_ = true; pointer_ = id; }    // one finger at a time
        else if (pressed_ && id != pointer_ && kind != Event::Kind::Wheel) return;
        else if (!pressed_ && (kind == Event::Kind::Up || kind == Event::Kind::Cancel)) return;
        POINTER_INPUT_TYPE type = PT_MOUSE;
        (void)GetPointerType(id, &type);
        if (kind == Event::Kind::Move && !pressed_ && type != PT_MOUSE) return;
        POINT point = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(window_, &point);
        Event e;
        e.What = kind;
        e.X = static_cast<float>(point.x) / Scale();
        e.Y = static_cast<float>(point.y) / Scale();
        e.Touch = type != PT_MOUSE && type != PT_TOUCHPAD;
        if (kind == Event::Kind::Wheel) e.Delta = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / WHEEL_DELTA;
        if (kind == Event::Kind::Up || kind == Event::Kind::Cancel) pressed_ = false;
        Input(e);
    }
    std::wstring AudioText()
    {
        std::wstring name;
        HRESULT error = S_OK;
        wchar_t code[16];
        switch (music_.Audio.State(&name, &error)) {
        case AudioState::Running: return name;
        case AudioState::NoDevice: return L(L"No audio device. Trying again.", L"音声デバイスがありません。再試行しています。");
        case AudioState::Failed: swprintf_s(code, L"0x%08lX", static_cast<unsigned long>(error)); return std::wstring(L(L"Audio error ", L"音声エラー ")) + code;
        default: return L(L"Starting\u2026", L"開始しています\u2026");
        }
    }

    // --- Files ----------------------------------------------------------------------------
    void SaveSettings() { if (!folder_.empty()) (void)WriteFileText(folder_ + L"\\settings.json", SaveJson(settings_)); }

    // --- Notification area ----------------------------------------------------------------
    void SetVisible(bool visible)
    {
        output_.SetVisible(visible);
        if (visible) SetTimer(window_, kFrameTimer, USER_TIMER_MINIMUM + 6, nullptr);
        else KillTimer(window_, kFrameTimer);
    }
    void AddTrayIcon()
    {
        NOTIFYICONDATAW icon = {sizeof(icon)};
        icon.hWnd = window_;
        icon.uID = 1;
        icon.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
        icon.uCallbackMessage = WM_TRAY;
        icon.hIcon = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
        wcscpy_s(icon.szTip, L"EpiHaptics Studio");
        // NIM_ADD fails while there is no taskbar yet, and also if the icon exists already, for
        // example because the shell was slow to answer the last time.
        inTray_ = Shell_NotifyIconW(NIM_ADD, &icon) || Shell_NotifyIconW(NIM_MODIFY, &icon);
        if (!inTray_) { SetTimer(window_, kTrayTimer, 1000, nullptr); return; }
        KillTimer(window_, kTrayTimer);
        icon.uVersion = NOTIFYICON_VERSION_4;
        trayVersion4_ = Shell_NotifyIconW(NIM_SETVERSION, &icon) != FALSE;
    }
    void RemoveTrayIcon()
    {
        wantTray_ = false;
        KillTimer(window_, kTrayTimer);
        NOTIFYICONDATAW icon = {sizeof(icon)};
        icon.hWnd = window_;
        icon.uID = 1;
        if (inTray_) (void)Shell_NotifyIconW(NIM_DELETE, &icon);
        inTray_ = false;
    }
    // Hidden also without an icon: at logon the taskbar comes later, and a second start of the
    // program always brings the window back.
    void Hide()
    {
        wantTray_ = true;
        if (!inTray_) AddTrayIcon();
        // A window that was never shown stays alone: the first ShowWindow() of a process can be
        // overruled by the way it was started.
        if (IsWindowVisible(window_)) ShowWindow(window_, SW_HIDE);
        SetVisible(false);
        KillTimer(window_, kSaveTimer);
        SaveSettings();
    }
    void Show()
    {
        const int command = firstShow_ ? firstShow_ : IsIconic(window_) ? SW_RESTORE : SW_SHOW;
        firstShow_ = 0;
        ShowWindow(window_, command);
        if (!IsWindowVisible(window_)) ShowWindow(window_, command);    // the first one can be overruled
        if (!SetForegroundWindow(window_)) {
            // Not allowed to take the focus: at least come to the front.
            SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            SetWindowPos(window_, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        RemoveTrayIcon();
        SetVisible(true);
        ReadAutostart();
    }
    void Menu(POINT at)
    {
        // One click can arrive as two messages. The second one comes while the menu is open.
        if (menuOpen_) return;
        if (at.x == 0 && at.y == 0) GetCursorPos(&at);
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        AppendMenuW(menu, MF_STRING, kMenuOpen, L(L"Open EpiHaptics Studio", L"EpiHaptics Studioを開く"));
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        const auto check = [&](UINT id, const wchar_t* text, bool on, bool usable) { AppendMenuW(menu, MF_STRING | (on ? MF_CHECKED : 0) | (usable ? 0 : MF_GRAYED), id, text); };
        check(kMenuEnabled, L(L"Haptics on", L"振動オン"), settings_.Enabled, true);
        check(kMenuTouch, L(L"Touch", L"タッチ"), settings_.Touch.On, settings_.Enabled);
        check(kMenuKeys, L(L"Typing", L"キー入力"), settings_.Keys.On, settings_.Enabled);
        check(kMenuMusic, L(L"Music", L"音楽"), settings_.Music.On, settings_.Enabled);
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kMenuExit, L(L"Exit", L"終了"));
        SetMenuDefaultItem(menu, kMenuOpen, FALSE);
        SetForegroundWindow(window_);           // otherwise the menu does not close by itself
        menuOpen_ = true;
        TrackPopupMenuEx(menu, TPM_RIGHTBUTTON, at.x, at.y, window_, nullptr);
        menuOpen_ = false;
        PostMessageW(window_, WM_NULL, 0, 0);
        DestroyMenu(menu);
    }
    void Command(UINT id)
    {
        if (id == kMenuOpen) Show();
        else if (id == kMenuExit) DestroyWindow(window_);
        else if (id == kMenuEnabled || (id >= kMenuTouch && id <= kMenuMusic)) {
            bool& value = id == kMenuEnabled ? settings_.Enabled : id == kMenuTouch ? settings_.Touch.On : id == kMenuKeys ? settings_.Keys.On : settings_.Music.On;
            value = !value;
            SettingsChanged();
            InvalidateRect(window_, nullptr, FALSE);
        }
    }
    void Shutdown()
    {
        if (finished_) return;
        finished_ = true;
        RemoveTrayIcon();
        music_.Audio.Stop();
        output_.Stop();                         // the driver ends what is still playing
        SaveSettings();
    }

    HINSTANCE instance_ = nullptr;
    HWND window_ = nullptr;
    UINT taskbarCreated_ = 0, drawFailures_ = 0;
    UINT32 pointer_ = 0;
    LRESULT drawn_ = 0;
    bool software_ = false, pressed_ = false, finished_ = false;
    bool wantTray_ = false, inTray_ = false;    // the icon should be there, and is
    bool trayVersion4_ = false, menuOpen_ = false;
    int firstShow_ = 0;                         // how to show the window for the first time, 0: done
    Autostart autostart_;
    std::wstring folder_;
    ComPtr<ID2D1Factory> d2d_;
    ComPtr<IDWriteFactory> write_;
    ComPtr<ID2D1HwndRenderTarget> target_;
    Settings settings_;
    Snapshot snapshot_;
    Gui gui_;
    View view_;
    RawInputSource input_;
    Output output_;
    Music music_{output_};
};

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int)
{
    bool tray = false, software = false;
    std::wstring data, autostart;
    for (int i = 1; i < __argc; ++i) {
        const std::wstring option = __wargv[i];
        if (option == L"--tray") tray = true;
        if (option == L"--software") software = true;
        if (option == L"--data" && i + 1 < __argc) data = __wargv[++i];
        if (option == L"--autostart") autostart = i + 1 < __argc ? __wargv[++i] : L"?";
    }
    if (!data.empty()) CreateDirectoryW(data.c_str(), nullptr);
    if (!autostart.empty()) {
        if (autostart != L"on" && autostart != L"off") return 2;
        return MakeAutostart(data).Set(autostart == L"on") == ERROR_SUCCESS ? 0 : 1;
    }
    // One program at a time: two would vibrate twice.
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\EpiHapticsStudio");
    for (int tries = 0; GetLastError() == ERROR_ALREADY_EXISTS; ++tries) {
        // FindWindow() also finds a hidden window.
        if (const HWND other = FindWindowW(kClassName, nullptr)) {
            if (tray) return 0;                 // already running, and nobody asked for the window
            DWORD process = 0;
            GetWindowThreadProcessId(other, &process);
            AllowSetForegroundWindow(process);
            // Only an answer counts: a program that is just ending does not give one.
            DWORD_PTR shown = 0;
            if (SendMessageTimeoutW(other, WM_SHOW_AGAIN, 0, 0, SMTO_ABORTIFHUNG, 3000, &shown) && shown == 1) return 0;
        }
        // It has no window yet, or it is about to end: then this one takes over.
        if (tries == 50) return 1;
        if (mutex) CloseHandle(mutex);
        Sleep(100);
        mutex = CreateMutexW(nullptr, FALSE, L"Local\\EpiHapticsStudio");
    }
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return 1;
    int result = 0;
    {
        const std::unique_ptr<App> app = std::make_unique<App>();
        result = app->Run(instance, tray, software, data);
    }
    CoUninitialize();
    if (mutex) CloseHandle(mutex);
    return result;
}

// SPDX-License-Identifier: MIT
//
// Drives the interface of EpiHaptics Studio with simulated fingers and mouse, without a window.
//   studio_ui_test.exe DIRECTORY     also writes pictures of every page (PNG)
#include "check.hxx"
#include "../src/studio/view.hxx"
#include "../src/studio/autostart.hxx"
#pragma comment(lib, "advapi32")
#include <wincodec.h>
#pragma comment(lib, "d2d1")
#pragma comment(lib, "dwrite")
#pragma comment(lib, "ole32")
#pragma comment(lib, "windowscodecs")

using namespace epi::studio;

struct Rig {
    ComPtr<ID2D1Factory> D2d;
    ComPtr<IDWriteFactory> Write;
    ComPtr<IWICImagingFactory> Wic;
    ComPtr<IWICBitmap> Bitmap;
    ComPtr<ID2D1RenderTarget> Target;
    Gui G;
    View V;
    Settings S;
    Snapshot N;
    float W, H;
    double Now = 1;
    Requests Last;

    Rig(float w, float h, float scale = 2) : W(w), H(h)
    {
        CHECK(SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, D2d.GetAddressOf())));
        CHECK(SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(Write.GetAddressOf()))));
        CHECK(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Wic))));
        CHECK(SUCCEEDED(Wic->CreateBitmap(static_cast<UINT>(w * scale), static_cast<UINT>(h * scale), GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &Bitmap)));
        const auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96 * scale, 96 * scale);
        CHECK(SUCCEEDED(D2d->CreateWicBitmapRenderTarget(Bitmap.Get(), props, &Target)));
        G.Write = Write.Get();
        N.Connected = true;
        N.Status.Plays = 42;
        N.Hits = 128;
        N.Heat = 17;
        N.LastStrength = 80;
        V.AudioText = L"Speakers (TFA9873 Audio)";
    }
    Requests Send(Event::Kind kind, float x = 0, float y = 0, bool touch = false, float delta = 0, uint32_t code = 0)
    {
        Event e;
        e.What = kind; e.X = x; e.Y = y; e.Touch = touch; e.Delta = delta; e.Code = code;
        Now += 0.016;
        const Requests r = V.Run(G, nullptr, e, Now, W, H, &S, N);
        Last.Changed |= r.Changed;
        Last.AutoStart |= r.AutoStart; Last.Hide |= r.Hide; Last.Exit |= r.Exit;
        if (r.Play) { CHECK(!Last.Play); Last.Play = r.Play; }
        return r;
    }
    void Tap(float x, float y, bool touch = true) { Send(Event::Kind::Down, x, y, touch); Send(Event::Kind::Up, x, y, touch); }
    void Drag(float x0, float y0, float x1, float y1, bool touch = true)
    {
        Send(Event::Kind::Down, x0, y0, touch);
        for (int i = 1; i <= 10; ++i) Send(Event::Kind::Move, x0 + (x1 - x0) * static_cast<float>(i) / 10, y0 + (y1 - y0) * static_cast<float>(i) / 10, touch);
        Now += 0.2;                             // rest, so that the list does not roll on
        Send(Event::Kind::Up, x1, y1, touch);
    }
    void Draw()
    {
        Target->BeginDraw();
        (void)V.Run(G, Target.Get(), {}, Now += 0.016, W, H, &S, N);
        CHECK(SUCCEEDED(Target->EndDraw()));
    }
    void Save(const std::wstring& path)
    {
        Draw();
        Draw();                                 // now the cards know their height
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapEncoder> encoder;
        ComPtr<IWICBitmapFrameEncode> frame;
        CHECK(SUCCEEDED(Wic->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)));
        CHECK(SUCCEEDED(Wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) && SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)));
        CHECK(SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->WriteSource(Bitmap.Get(), nullptr)));
        CHECK(SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit()));
    }
};

// Wide layout: the panel starts at 36 % of 1000 = 360; one row of four tabs.
static float Left(const Rig& r) { return r.W >= 760 ? 360.0f : 0.0f; }
static float Top(const Rig& r) { return r.W >= 760 ? 8.0f : std::clamp(r.H * 0.27f, 170.0f, 300.0f) + 8; }
static void Tab(Rig& r, int index)
{
    const float left = Left(r), w = (r.W - left - 24) / 4;
    r.Tap(left + 12 + w * (static_cast<float>(index) + 0.5f), Top(r) + 23);
    CHECK(r.V.CurrentPage() == index);
}

static void Pages(const wchar_t* directory)
{
    for (const bool wide : {true, false}) for (int page = 0; page < View::kPages; ++page) {
        Rig r(wide ? 1000.0f : 393.0f, wide ? 760.0f : 873.0f);
        r.V.SystemJapanese = !wide;
        Tab(r, page);
        r.S.Music.On = true;
        r.V.Audio.Kick = 0.9f; r.V.Audio.Snare = 0.5f; r.V.Audio.Hat = 0.3f; r.V.Audio.Low = 0.7f; r.V.Audio.Mid = 0.4f; r.V.Audio.Level = 0.6f; r.V.Audio.Beat = 1;
        r.Draw();
        ++r.N.Hits;                             // a hit runs through the dots
        r.Draw();
        CHECK(r.V.Moving(r.Now) && !r.V.Moving(r.Now + 1));
        for (int i = 0; i < 9; ++i) r.Draw();
        if (directory) r.Save(std::wstring(directory) + (wide ? L"\\wide" : L"\\phone") + std::to_wstring(page) + L".png");
        for (int i = 0; i < 100; ++i) r.Send(Event::Kind::Wheel, r.W - 20, r.H - 40, false, -3);   // to the end of the page
        r.Draw();
        if (directory) r.Save(std::wstring(directory) + (wide ? L"\\wide" : L"\\phone") + std::to_wstring(page) + L"_end.png");
    }
    // Without a driver, blocked, paused, old driver
    Rig r(393, 873, 1);
    Tab(r, View::kTester);
    r.N.Connected = false; r.Draw();
    r.V.AccessDenied = true; r.Draw();
    r.N.Connected = true; r.N.Status.Blocked = 0x410; r.N.LastResult = DevResult::Denied; r.Draw();
    r.S.Enabled = false; r.V.InputFailed = true;
    for (int page = 0; page < View::kPages; ++page) { Tab(r, page); r.Draw(); }
}

// Taps down a column until something happens.
template <class F> static bool Find(Rig& r, float x, F done)
{
    for (float y = Top(r) + 60; y < r.H - 4; y += 6) {
        const std::string before = SaveJson(r.S);
        r.Tap(x, y);
        if (done()) return true;
        CHECK(SaveJson(r.S) == before || r.Last.Changed);           // nothing changes silently
        (void)LoadJson(before, &r.S);
        r.Last = {};
        if (r.G.KeypadOpen()) r.Send(Event::Kind::Char, 0, 0, false, 0, 0x1B);
    }
    return false;
}

static void Switches()
{
    const float x = 1000 - 12 - 14 - 20;                            // the knobs on the right
    Rig r(1000, 1400, 1);
    Tab(r, View::kFeedback);
    CHECK(Find(r, x, [&] { return !r.S.Enabled; }) && r.Last.Changed);
    r.S.Enabled = true;
    CHECK(Find(r, x, [&] { return !r.S.Touch.On; }) && r.S.Enabled && r.S.Keys.On);
    CHECK(Find(r, x, [&] { return r.S.Touch.Mouse; }));
    CHECK(Find(r, x, [&] { return !r.S.Keys.On; }));
    CHECK(Find(r, 900, [&] { return r.S.Touch.Kind == Style::Thud; }) && r.S.Keys.Kind == Style::Tick);
    CHECK(Find(r, 900, [&] { return r.S.Keys.Kind == Style::Thud; }));
    Tab(r, View::kMusic);
    CHECK(Find(r, x, [&] { return r.S.Music.On; }));
    CHECK(Find(r, 680, [&] { return r.S.Music.Mode == MusicMode::BassPulse; }) && Find(r, 900, [&] { return r.S.Music.Mode == MusicMode::BeatSnap; }));
    Tab(r, View::kSettings);
    CHECK(Find(r, x, [&] { return !r.S.App.Tray; }));
    CHECK(Find(r, 900, [&] { return r.S.App.Language == 2; }));
    r.Last = {};
    CHECK(Find(r, x, [&] { return r.Last.AutoStart; }) && r.V.AutoStart && !r.Last.Hide && !r.Last.Exit);
    CHECK(Find(r, 500, [&] { return r.Last.Hide; }) && !r.Last.Exit);
    r.Last = {};
    CHECK(Find(r, 850, [&] { return r.Last.Exit; }));
}

static void Pads()
{
    Rig r(1000, 1400, 1);
    r.S.Tester.Strength = 73;
    Tab(r, View::kTester);
    r.Last = {};
    std::vector<Hit> found;
    for (float y = Top(r) + 142; y < 700; y += 10) for (const float x : {470.0f, 680.0f, 890.0f}) {
        r.S.Tester.Strength = 73;
        r.Tap(x, y);
        if (!r.Last.Play) continue;
        const Hit h = *r.Last.Play;
        r.Last = {};
        CHECK(h.Strength == 73 && h.From == Source::Tester);
        bool known = false;
        for (const Hit& f : found) known = known || (f.What == h.What && f.Effect == h.Effect);
        if (!known) found.push_back(h);
    }
    CHECK(found.size() == EPIHAP_EFFECT_COUNT + 2);                 // and the buzz, and STOP
    for (const Hit& f : found) CHECK(f.What != Hit::Kind::Buzz || f.Ms == 200);
    // A finger that scrolls over the pads does not press one.
    r.Drag(680, 400, 680, 200);
    CHECK(!r.Last.Play);
}

static void Sliders()
{
    Rig r(393, 1600, 1);
    Tab(r, View::kFeedback);
    CHECK(Find(r, 393 - 60, [&] { return r.G.KeypadOpen(); }));     // the number of the first slider: touch strength
    for (const char c : {'8', '4', '\r'}) r.Send(Event::Kind::Char, 0, 0, false, 0, static_cast<uint32_t>(c));
    r.Send(Event::Kind::None);
    CHECK(r.S.Touch.Strength == 84);
    r.Send(Event::Kind::Key, 0, 0, false, 0, VK_RIGHT);
    CHECK(r.S.Touch.Strength == 85 && r.Last.Changed);
    // The rate limit of the music: found by typing 12 into every number of the page.
    Tab(r, View::kMusic);
    for (float y = Top(r) + 60; y < 900 && r.S.Music.MaxRate != 12; y += 12) {
        r.Tap(393 - 60, y);
        if (!r.G.KeypadOpen()) continue;
        for (const char c : {'1', '2', '\r'}) r.Send(Event::Kind::Char, 0, 0, false, 0, static_cast<uint32_t>(c));
        r.Send(Event::Kind::None);
    }
    CHECK(r.S.Music.MaxRate == 12);
}

// Autostart, against a private registry file. HKCU is not opened.
static void StartWithWindows()
{
    CHECK(AutostartCommand(L"C:\\Program Files\\Haptics\\EpiHapticsStudio.exe") == L"\"C:\\Program Files\\Haptics\\EpiHapticsStudio.exe\" --tray");
    CHECK(ProgramPath().size() > 4 && ProgramPath().find(L"studio_ui_test.exe") != std::wstring::npos);
    wchar_t folder[MAX_PATH], hive[MAX_PATH];
    CHECK(GetTempPathW(MAX_PATH, folder) != 0 && GetTempFileNameW(folder, L"ehs", 0, hive) != 0);
    DeleteFileW(hive);                                              // only the name was needed
    const std::wstring here = L"C:\\a b\\EpiHapticsStudio.exe";
    const Autostart a(here, hive);
    CHECK(!a.Enabled() && a.Set(false) == ERROR_SUCCESS && !a.Enabled());
    CHECK(a.Set(true) == ERROR_SUCCESS && a.Enabled() && a.Set(true) == ERROR_SUCCESS && a.Enabled());
    CHECK(Autostart(L"c:\\A B\\epihapticsstudio.EXE", hive).Enabled());
    CHECK(!Autostart(L"D:\\EpiHapticsStudio.exe", hive).Enabled());     // a copy elsewhere

    auto approved = [&](BYTE first) {                               // what the settings of Windows write
        HKEY root = nullptr;
        const BYTE data[12] = {first};
        CHECK(RegLoadAppKeyW(hive, &root, KEY_ALL_ACCESS, 0, 0) == ERROR_SUCCESS);
        CHECK(RegSetKeyValueW(root, kApprovedKey, kRunValue, REG_BINARY, data, sizeof(data)) == ERROR_SUCCESS);
        wchar_t text[128];
        DWORD size = sizeof(text);
        CHECK(RegGetValueW(root, kRunKey, kRunValue, RRF_RT_REG_SZ, nullptr, text, &size) == ERROR_SUCCESS && AutostartCommand(here) == text);
        RegCloseKey(root);
    };
    approved(3);
    CHECK(!a.Enabled());
    approved(2);
    CHECK(a.Enabled());
    approved(3);
    CHECK(a.Set(true) == ERROR_SUCCESS && a.Enabled());
    CHECK(a.Set(false) == ERROR_SUCCESS && !a.Enabled());
    // A file that cannot be opened is an error, and not a reason to use HKCU.
    const Autostart broken(here, L"Z:\\does not exist\\x.hive");
    CHECK(!broken.Enabled() && broken.Set(true) != ERROR_SUCCESS && broken.Set(false) != ERROR_SUCCESS);
    for (const wchar_t* end : {L"", L".LOG1", L".LOG2"}) DeleteFileW((std::wstring(hive) + end).c_str());
}

// Random input on every page: no crash, and every value stays in its range.
static void Monkey()
{
    uint32_t seed = 5;
    auto next = [&](uint32_t n) { return (seed = seed * 1664525 + 1013904223, (seed >> 8) % n); };
    for (const bool wide : {true, false}) {
        Rig r(wide ? 1000.0f : 360.0f, wide ? 700.0f : 640.0f, 1);
        for (int i = 0; i < 12000; ++i) {
            const Event::Kind kinds[] = {Event::Kind::Down, Event::Kind::Move, Event::Kind::Move, Event::Kind::Move, Event::Kind::Up, Event::Kind::Up, Event::Kind::Wheel, Event::Kind::Key, Event::Kind::Char, Event::Kind::Cancel, Event::Kind::None};
            const Event::Kind k = kinds[next(11)];
            r.Last = {};
            r.Send(k, static_cast<float>(next(1010)) - 5, static_cast<float>(next(710)) - 5, next(2) != 0, static_cast<float>(next(7)) - 3, k == Event::Kind::Char ? L"0123456789.\r\b\x1B"[next(14)] : VK_PRIOR + next(8));
            if (i % 400 == 0) r.Draw();
        }
        Settings copy;
        CHECK(LoadJson(SaveJson(r.S), &copy) && SaveJson(copy) == SaveJson(r.S));   // reading clamps
    }
}

int wmain(int argc, wchar_t** argv)
{
    CHECK(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)));
    Pages(argc > 1 ? argv[1] : nullptr);
    Switches();
    Pads();
    Sliders();
    StartWithWindows();
    Monkey();
    std::printf("studio_ui_test: %d checks\n", g_checks);
    return 0;
}

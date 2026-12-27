// SPDX-License-Identifier: MIT
//
// The interface of EpiHaptics Studio: the motor as a field of dots on one side, controls on the
// other, or one above the other on a narrow screen. Changes *Settings; everything else leaves
// through Requests.
#pragma once
#include "audio_analysis.hxx"
#include "gui.hxx"
#include "player.hxx"
#include <optional>

namespace epi {
namespace studio {

struct Requests {
    bool Changed = false;                       // *Settings
    std::optional<Hit> Play;                    // from the tester
    bool AutoStart = false;                     // View::AutoStart was switched
    bool Hide = false, Exit = false;            // the buttons on the settings page
};

class View {
public:
    enum Page { kFeedback, kMusic, kTester, kSettings, kPages };
    bool SystemJapanese = false;
    std::wstring AudioText;                     // state of the sound input
    AudioFeatures Audio;
    bool InputFailed = false;                   // Raw Input refused
    bool AccessDenied = false;                  // the driver is there, but only for administrators
    bool AutoStart = false, AutoStartFailed = false;    // from the registry

    int CurrentPage() const { return page_; }
    // True while the picture of the motor moves.
    bool Moving(double now) const { return now - rippleAt_ < kRippleSeconds; }

    Requests Run(Gui& gui, ID2D1RenderTarget* target, const Event& event, double now, float width, float height, Settings* settings, const Snapshot& snap)
    {
        g_ = &gui;
        s_ = settings;
        n_ = &snap;
        out_ = {};
        now_ = now;
        japanese_ = s_->App.Language == 2 || (s_->App.Language == 0 && SystemJapanese);
        if (snap.Hits != hits_) { hits_ = snap.Hits; rippleAt_ = now; }
        gui.Begin(target, event, now, width, height);
        if (target) { target->Clear(D2D1::ColorF(color::Bg)); gui.DotField(); }
        const bool wide = width >= 760 || width > height * 1.15f;
        const float split = wide ? std::clamp(width * 0.36f, 260.0f, 460.0f) : std::clamp(height * 0.27f, 170.0f, 300.0f);
        Canvas(wide ? Rect{0, 0, split, height} : Rect{0, 0, width, split}, wide);
        Panel(wide ? Rect{split, 0, width, height} : Rect{0, split, width, height});
        gui.End();
        return out_;
    }

private:
    static constexpr double kRippleSeconds = 0.45;
    const wchar_t* L(const wchar_t* english, const wchar_t* japanese) const { return japanese_ ? japanese : english; }

    // --- The motor ------------------------------------------------------------------------
    void Canvas(const Rect& r, bool wide)
    {
        Gui& g = *g_;
        g.Dots(r.left + 16, r.top + 14, L"HAPTICS STUDIO", 1.8f);
        const bool blocked = n_->Connected && (n_->LastResult == DevResult::Denied || (n_->Status.Blocked & ~EPIHAP_BLOCK_NOT_PROBED) != 0);
        const bool failed = n_->LastResult == DevResult::Failed;
        const wchar_t* state = !n_->Connected ? AccessDenied ? L(L"DRIVER TOO OLD", L"ドライバーが古い") : L(L"NO DRIVER", L"ドライバー未接続")
                             : blocked ? L"BLOCKED" : failed ? L(L"ERROR", L"エラー") : !s_->Enabled ? L(L"PAUSED", L"一時停止中") : L"READY";
        g.Mono(Rect{r.left + 170, r.top + 6, r.right - 16, r.top + 34}, state, 11,
               !n_->Connected || blocked || failed ? color::SignalText : s_->Enabled ? color::Success : color::Secondary, Align::Right);
        g.Fill(Rect{r.left + 16, r.top + 40, r.right - 16, r.top + 41}, color::Line);

        const float bottom = r.bottom - 14;
        auto readout = [&](float x, float y, const wchar_t* label, const std::wstring& value) {
            g.Label(MakeRect(x, y, 84, 14), label, 10);
            g.Dots(x, y + 17, value, 2.3f);
        };
        readout(r.left + 16, r.top + 54, L(L"HITS", L"回数"), std::to_wstring(n_->Hits));
        readout(r.left + 16, r.top + 104, L(L"HEAT %", L"発熱 %"), std::to_wstring(std::min(n_->Heat, 999u)));

        // A round field of dots. A hit runs through it from the middle.
        const Point c = wide ? Point{(r.left + r.right) / 2, (r.top + 150 + bottom) / 2} : Point{(r.left + 100 + r.right) / 2, (r.top + 46 + bottom) / 2};
        const float radius = std::max(20.0f, wide ? std::min((r.right - r.left) / 2 - 20, (bottom - r.top - 150) / 2) : std::min((r.right - r.left - 116) / 2, (bottom - r.top - 48) / 2));
        const float pitch = radius / 9.5f;
        const float age = static_cast<float>(std::clamp((now_ - rippleAt_) / kRippleSeconds, 0.0, 1.0));
        const float power = Moving(now_) ? (0.4f + 0.6f * static_cast<float>(n_->LastStrength) / 100) * (1 - age) : 0;
        for (int row = -9; row <= 9; ++row) for (int column = -9; column <= 9; ++column) {
            const float d = std::sqrt(static_cast<float>(row * row + column * column));
            if (d > 9.3f) continue;
            const float wave = std::exp(-0.35f * (d - 10 * age) * (d - 10 * age)) * power;
            const Point p{c.x + static_cast<float>(column) * pitch, c.y + static_cast<float>(row) * pitch};
            g.Circle(p, pitch * (0.14f + 0.28f * wave), d < 0.5f && power > 0 ? color::Signal : color::Display, std::min(1.0f, 0.22f + wave));
        }
    }

    // --- The controls ---------------------------------------------------------------------
    void Panel(const Rect& r)
    {
        Gui& g = *g_;
        const wchar_t* names[kPages] = {L"FEEDBACK", L"MUSIC", L"TESTER", L"SETTINGS"};
        g.BeginColumn(r.left + 12, r.right - 12, r.top + 8);
        const Rect row = g.Row(46, 6);
        g.Fill(row, color::Bg, 23);
        g.Frame(row, color::Line2, 23);
        for (int i = 0; i < kPages; ++i) {
            if (!g.Button(Gui::Id("tab", i), Gui::Cell(Inset(row, 3), i, kPages, 2), names[i], page_ == i, true, true, 12)) continue;
            page_ = i;
            scroll_ = 0;
        }
        g.BeginScroll(Rect{r.left, g.Cursor(), r.right, r.bottom}, &scroll_, page_);
        switch (page_) {
        case kFeedback: Feedback(); break;
        case kMusic: Music(); break;
        case kTester: Tester(); break;
        default: Options(); break;
        }
        g.EndScroll();
    }

    void Slide(const char* id, const wchar_t* label, int* value, int lo, int hi, const wchar_t* unit = L"%")
    {
        SliderStyle style;
        style.Unit = unit;
        if (g_->Slider(Gui::Id(id), label, value, lo, hi, style)) out_.Changed = true;
    }
    void Check(const char* id, const wchar_t* label, bool* value) { if (g_->Toggle(Gui::Id(id), g_->Row(40, 4), label, value)) out_.Changed = true; }
    template <class E, size_t N> void Choice(const char* id, const wchar_t* const (&names)[N], E* value)
    {
        const Rect row = g_->Row(44, 8);
        for (size_t i = 0; i < N; ++i) {
            if (!g_->Button(Gui::Id(id, static_cast<int>(i)), Gui::Cell(row, static_cast<int>(i), static_cast<int>(N), 6), names[i], static_cast<size_t>(*value) == i)) continue;
            *value = static_cast<E>(i);
            out_.Changed = true;
        }
    }
    void Styles(const char* id, Style* style)
    {
        const wchar_t* const names[] = {L"TICK", L"CLICK", L"THUD"};
        Choice(id, names, style);
    }
    void Master()
    {
        Check("master", L(L"Haptics in the background", L"バックグラウンドの振動"), &s_->Enabled);
        if (!s_->Enabled) g_->Note(L(L"Paused. Touch, typing and music do not vibrate. The tester still does.", L"一時停止中です。タッチ・入力・音楽では振動しません(テスターは使えます)。"), 34);
    }

    void Feedback()
    {
        Gui& g = *g_;
        g.Section(L(L"Everything", L"全体"));
        Master();
        if (InputFailed) g.Note(L(L"Windows did not allow listening to input.", L"入力を監視できませんでした。"), 18, color::SignalText);

        g.Section(L(L"Touch", L"タッチ"));
        Check("touch", L(L"Vibrate when a finger touches the screen", L"画面に触れたときに振動"), &s_->Touch.On);
        Slide("touchstrength", L(L"Strength", L"強さ"), &s_->Touch.Strength, 1, 100);
        Styles("touchstyle", &s_->Touch.Kind);
        Slide("interval", L(L"Shortest interval", L"最短の間隔"), &s_->Touch.IntervalMs, 15, 250, L"ms");
        g.Note(L(L"Only the first contact counts. Swiping and scrolling do not vibrate.", L"触れた瞬間だけ振動します。スワイプやスクロール中は振動しません。"), 34);
        Check("mouse", L(L"Mouse clicks too", L"マウスのクリックでも振動"), &s_->Touch.Mouse);

        g.Section(L(L"Typing", L"キー入力"));
        Check("keys", L(L"Vibrate on every key press", L"キーを押すたびに振動"), &s_->Keys.On);
        Slide("keystrength", L(L"Strength", L"強さ"), &s_->Keys.Strength, 1, 100);
        Styles("keystyle", &s_->Keys.Kind);
        g.Note(L(L"Held keys vibrate once. On the touch keyboard, touch and key are felt as one. What you type is never stored or sent.",
                 L"押しっぱなしは1回だけ。タッチキーボードではタッチと入力を1回にまとめます。入力した内容の保存や送信はしません。"), 50);
    }

    void Music()
    {
        Gui& g = *g_;
        g.Section(L(L"Music sync", L"音楽シンク"));
        Check("music", L(L"Vibrate to the music", L"音楽に合わせて振動"), &s_->Music.On);
        if (!s_->Enabled) g.Note(L(L"Paused on the FEEDBACK page or in the tray menu.", L"FEEDBACKページかトレイメニューで一時停止中です。"), 18, color::SignalText);
        const wchar_t* const names[] = {L"KICK PUNCH", L"BASS PULSE", L"BEAT + SNAP"};
        Choice("mode", names, &s_->Music.Mode);
        const wchar_t* notes[] = {L(L"One crisp punch for every kick drum.", L"キック1発ごとに、キレのある一撃。"),
                                  L(L"Deep hits, and a pulse while the bass goes on.", L"重い一撃に加えて、ベースが続く間は脈打ちます。"),
                                  L(L"Kicks, with light ticks for snares and hi-hats.", L"キックに加えて、スネアやハイハットで軽いティック。")};
        g.Note(notes[static_cast<size_t>(s_->Music.Mode)], 34);
        Slide("musicstrength", L(L"Strength", L"強さ"), &s_->Music.Strength, 1, 100);
        Slide("punch", L(L"Sensitivity", L"感度"), &s_->Music.Punch, 0, 100);
        Slide("maxrate", L(L"Most hits a second", L"最大ヒット数(毎秒)"), &s_->Music.MaxRate, 8, 30, L"/s");

        const Rect meter = g.Row(84);
        g.Fill(meter, color::Bg, kRadiusControl);
        g.Frame(meter, color::Line, kRadiusControl);
        const float bars[6] = {Audio.Kick, Audio.Snare, Audio.Hat, Audio.Low, Audio.Mid, Audio.Level};
        const wchar_t* labels[6] = {L"KICK", L"SNARE", L"HAT", L"BASS", L"MID", L"LEVEL"};
        for (int i = 0; i < 6; ++i) {
            const Rect cell = Gui::Cell(Inset(meter, 8), i, 6, 6);
            const float height = (cell.bottom - cell.top - 16) * bars[i];
            g.Fill(Rect{cell.left, cell.bottom - 16 - std::max(1.5f, height), cell.right, cell.bottom - 16}, i < 3 ? color::Display : color::Secondary);
            g.Mono(Rect{cell.left - 4, cell.bottom - 14, cell.right + 4, cell.bottom}, labels[i], 10, color::Secondary, Align::Center);
        }
        if (Audio.Beat > 0.3f) g.Circle({meter.right - 10, meter.top + 10}, 3.5f, color::Signal);
        g.Note(s_->Music.On && s_->Enabled ? AudioText : L(L"Off", L"オフ"));
        g.Note(L(L"Listens to what the speaker plays, at any volume. If a fast passage makes the motor warm, the hits get lighter instead of stopping.",
                 L"スピーカーの再生音を聞き取ります(音量は問いません)。速い連打でモーターが温まると、止めずに軽い振動へ切り替えます。"), 34);
    }

    void Tester()
    {
        Gui& g = *g_;
        g.Section(L(L"Try the motor", L"振動を試す"));
        Slide("teststrength", L(L"Strength", L"強さ"), &s_->Tester.Strength, 1, 100);
        struct Pad { const wchar_t* Name; Hit::Kind Kind; unsigned Effect; };
        const Pad pads[] = {{L"TICK", Hit::Kind::Effect, EPIHAP_EFFECT_TICK}, {L"CLICK", Hit::Kind::Effect, EPIHAP_EFFECT_CLICK}, {L"HEAVY", Hit::Kind::Effect, EPIHAP_EFFECT_HEAVY},
                            {L"DOUBLE", Hit::Kind::Effect, EPIHAP_EFFECT_DOUBLE}, {L"THUD", Hit::Kind::Effect, EPIHAP_EFFECT_THUD}, {L"BUZZ 200", Hit::Kind::Buzz, 0},
                            {L"EFFECT 0", Hit::Kind::Effect, EPIHAP_EFFECT_DTS0}, {L"EFFECT 1", Hit::Kind::Effect, EPIHAP_EFFECT_DTS0 + 1}, {L"EFFECT 2", Hit::Kind::Effect, EPIHAP_EFFECT_DTS0 + 2},
                            {L"EFFECT 3", Hit::Kind::Effect, EPIHAP_EFFECT_DTS0 + 3}, {L"EFFECT 4", Hit::Kind::Effect, EPIHAP_EFFECT_DTS0 + 4}, {L"EFFECT 5", Hit::Kind::Effect, EPIHAP_EFFECT_DTS0 + 5}};
        Rect row{};
        for (int i = 0; i < static_cast<int>(std::size(pads)); ++i) {
            if (i % 3 == 0) row = g.Row(i < 6 ? 64.0f : 48.0f, 6);
            if (g.Button(Gui::Id("pad", i), Gui::Cell(row, i % 3, 3, 6), pads[i].Name)) Play(pads[i].Kind, pads[i].Effect);
        }
        if (g.Button(Gui::Id("stop"), g.Row(48), L"STOP", true)) Play(Hit::Kind::Stop, 0);
        g.Note(L(L"Effects 0 to 5 come from the device tree and are all the same.", L"EFFECT 0〜5は端末のデバイスツリーの定義で、中身はすべて同じです。"), 34);

        g.Section(L(L"Driver", L"ドライバー"));
        auto line = [&](const wchar_t* name, const std::wstring& value, uint32_t rgb = color::Primary) {
            const Rect r = g.Row(28, 0);
            g.Text(r, name, 13, color::Secondary);
            g.Mono(r, value, 13, rgb, Align::Right);
            g.Fill(Rect{r.left, r.bottom - 1, r.right, r.bottom}, color::Line);
        };
        if (!n_->Connected) {
            line(L(L"State", L"状態"), AccessDenied ? L(L"needs driver 1.0.0.3", L"ドライバー1.0.0.3が必要") : L(L"not found", L"未接続"), color::SignalText);
            return;
        }
        const DevStatus& d = n_->Status;
        const bool unknown = d.Blocked == EPIHAP_BLOCK_NOT_PROBED;
        wchar_t text[32];
        swprintf_s(text, L"BLOCKED 0x%04X", d.Blocked);
        line(L(L"Verdict", L"判定"), d.Blocked == 0 ? L"SAFE_TO_DRIVE" : unknown ? L(L"checked at the first play", L"最初の再生時に確認") : text,
             d.Blocked == 0 ? color::Success : unknown ? color::Primary : color::SignalText);
        line(L(L"Motor", L"モーター"), d.Playing ? L(L"playing", L"動作中") : L(L"idle", L"停止"), d.Playing ? color::Signal : color::Primary);
        line(L(L"Played", L"再生回数"), std::to_wstring(d.Plays));
        swprintf_s(text, L"0x%02X", d.Fault);
        line(L(L"Fault register", L"フォルト"), text, (d.Fault & 4) != 0 ? color::SignalText : color::Primary);
        line(L(L"SPMI errors", L"SPMIエラー"), std::to_wstring(d.BusErrors), d.BusErrors ? color::SignalText : color::Primary);
        line(L(L"Watchdog stops", L"ウォッチドッグ停止"), std::to_wstring(d.WatchdogStops), d.WatchdogStops ? color::SignalText : color::Primary);
        line(L(L"Left out (rate, heat)", L"省いた回数(間隔・発熱)"), std::to_wstring(n_->Skipped));
    }
    void Play(Hit::Kind kind, unsigned effect)
    {
        Hit h;
        h.What = kind;
        h.Effect = effect;
        h.Ms = 200;
        h.Strength = s_->Tester.Strength;
        out_.Play = h;
    }

    void Options()
    {
        Gui& g = *g_;
        g.Section(L(L"Program", L"アプリ"));
        Check("tray", L(L"Keep running in background (minimize / close to tray)", L"最小化・閉じるでバックグラウンド(トレイ)に常駐"), &s_->App.Tray);
        if (g.Toggle(Gui::Id("autostart"), g.Row(40, 4), L(L"Start automatically with Windows (background)", L"Windows起動時にバックグラウンドで自動起動"), &AutoStart)) out_.AutoStart = true;
        if (AutoStartFailed) g.Note(L(L"Windows did not accept the change.", L"設定を変更できませんでした。"), 18, color::SignalText);
        const Rect leave = g.Row(48);
        if (g.Button(Gui::Id("hide"), Gui::Cell(leave, 0, 2), L(L"Hide to tray", L"トレイへ隠す"))) out_.Hide = true;
        if (g.Button(Gui::Id("exit"), Gui::Cell(leave, 1, 2), L(L"Exit", L"終了"))) out_.Exit = true;
        if (s_->App.Tray) g.Note(L(L"X only hides the window, the haptics go on. To quit, use Exit here or in the tray menu.", L"\u00D7で閉じても振動は続きます。完全に終わるには「終了」(ここかトレイのメニュー)を使ってください。"), 34);
        g.Section(L(L"Language", L"言語"));
        const wchar_t* const names[] = {L(L"System", L"システム"), L"English", L"日本語"};
        Choice("language", names, &s_->App.Language);
        g.Section(L"EpiHaptics Studio 1.0.0.2");
        g.Note(L(L"Independent open-source software, MIT license. Not made or endorsed by Nothing.", L"独立したオープンソースソフトウェア(MITライセンス)。Nothing社の製品ではありません。"), 34);
        g.Note(L(L"Keys: arrows \u00B11, Page Up/Down \u00B110 on the last slider. Tap a number to type it.", L"キー操作: 最後に触ったスライダーを矢印で\u00B11、PageUp/Downで\u00B110。数字をタップすると直接入力できます。"), 34);
    }

    Gui* g_ = nullptr;
    Settings* s_ = nullptr;
    const Snapshot* n_ = nullptr;
    Requests out_;
    double now_ = 0, rippleAt_ = -1e9;
    uint32_t hits_ = 0;
    int page_ = kFeedback;
    float scroll_ = 0;
    bool japanese_ = false;
};

} // namespace studio
} // namespace epi

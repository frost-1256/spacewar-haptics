// SPDX-License-Identifier: MIT
//
// The parts of EpiHaptics Studio without a window: settings, touches and keys, music, player.
#include "check.hxx"
#include "../src/studio/feedback.hxx"
#include "../src/studio/music_hits.hxx"
#include <memory>
#include <vector>
using namespace epi::studio;
namespace haptics = epi::haptics;

static void SettingsFile()
{
    Settings s;
    CHECK(s.Enabled && s.Touch.On && s.Keys.On && !s.Music.On && s.App.Tray && s.Touch.IntervalMs == 25 && s.Music.MaxRate == 25);
    s.Enabled = false;
    s.Touch = {false, 33, Style::Thud, 120, true};
    s.Keys = {false, 7, Style::Click};
    s.Music = {true, 91, 12, 17, MusicMode::BeatSnap};
    s.Tester.Strength = 5;
    s.App = {false, 2};
    const std::string text = SaveJson(s);
    Settings t;
    CHECK(LoadJson(text, &t) && SaveJson(t) == text);
    CHECK(!t.Enabled && !t.Touch.On && t.Touch.Strength == 33 && t.Touch.Kind == Style::Thud && t.Touch.IntervalMs == 120 && t.Touch.Mouse);
    CHECK(!t.Keys.On && t.Keys.Strength == 7 && t.Keys.Kind == Style::Click && t.Music.On && t.Music.Strength == 91 && t.Music.Punch == 12 && t.Music.MaxRate == 17 && t.Music.Mode == MusicMode::BeatSnap);
    CHECK(t.Tester.Strength == 5 && !t.App.Tray && t.App.Language == 2);
    // Out of range, unknown, missing, damaged
    Settings u;
    CHECK(LoadJson(R"({"format":"EpiHapticsStudio","touch":{"strength":900,"style":"bang","intervalMs":0},"keyboard":{"strength":-4,"on":"yes"},"music":{"maxRate":99},"new":[1]})", &u));
    CHECK(u.Touch.Strength == 100 && u.Touch.Kind == Style::Tick && u.Touch.IntervalMs == 15 && u.Music.MaxRate == 30 && u.Keys.Strength == 1 && u.Keys.On && u.Enabled);
    // A file of 1.0.0.1: its default interval becomes the new one, a chosen one stays.
    Settings old;
    CHECK(LoadJson(R"({"format":"EpiHapticsStudio","version":1,"touch":{"intervalMs":45}})", &old) && old.Touch.IntervalMs == 25);
    CHECK(LoadJson(R"({"format":"EpiHapticsStudio","version":1,"touch":{"intervalMs":60}})", &old) && old.Touch.IntervalMs == 60);
    CHECK(LoadJson(R"({"format":"EpiHapticsStudio","version":2,"touch":{"intervalMs":45}})", &old) && old.Touch.IntervalMs == 45);
    const std::string before = SaveJson(u);
    for (const char* bad : {"", "{", "[]", R"({"format":"EpiGlyphStudio","enabled":false})", R"({"enabled":false})"}) CHECK(!LoadJson(bad, &u) && SaveJson(u) == before);
}

static int Feed(TouchTracker& t, int count, std::vector<TouchContact> c, double now) { return t.Feed(count, c.data(), c.size(), now, 0.045); }

static void Touches()
{
    TouchTracker t;
    CHECK(Feed(t, 1, {{0, true}, {0, false}}, 1.00) == 1 && t.Down());
    for (int i = 1; i <= 200; ++i) CHECK(Feed(t, 1, {{0, true}, {0, false}}, 1.00 + 0.008 * i) == 0);      // a long swipe
    CHECK(Feed(t, 2, {{0, true}, {1, true}}, 2.61) == 1);           // a second finger
    CHECK(Feed(t, 2, {{0, false}, {1, true}}, 2.62) == 0 && t.Down());
    CHECK(Feed(t, 1, {{1, false}, {7, true}}, 2.63) == 0 && !t.Down());     // beyond the count: rubbish
    CHECK(Feed(t, 1, {{1, true}}, 2.65) == 0 && t.Down());          // lost for 20 ms while it moved
    CHECK(Feed(t, 1, {{1, false}}, 2.80) == 0 && Feed(t, 1, {{1, true}}, 2.90) == 1);
    CHECK(Feed(t, 1, {{1, false}}, 2.95) == 0);
    // One finger leaves without a word
    CHECK(Feed(t, 2, {{0, true}, {1, true}}, 3.1) == 2 && Feed(t, 1, {{0, true}}, 3.11) == 0);
    CHECK(Feed(t, 2, {{0, true}, {1, true}}, 3.3) == 1 && Feed(t, 0, {{0, false}}, 3.31) == 0 && !t.Down());
    // Three contacts in two reports
    CHECK(Feed(t, 3, {{4, true}, {5, true}}, 4) == 2 && Feed(t, 0, {{6, true}, {0, false}}, 4) == 1);
    CHECK(Feed(t, 3, {{4, true}, {5, true}}, 4.01) == 0 && Feed(t, 0, {{6, true}, {0, false}}, 4.01) == 0 && t.Down());
    // The end got lost: some seconds later it counts again
    CHECK(Feed(t, 1, {{4, true}}, 9) == 1);
    TouchTracker n;                                                 // no Contact Count
    CHECK(Feed(n, -1, {{0, true}, {1, false}}, 1) == 1 && Feed(n, -1, {{0, false}, {1, false}}, 1.1) == 0 && !n.Down());
}

static void Keys()
{
    KeyTracker k;
    CHECK(k.Down(30, 1));
    for (int i = 0; i < 100; ++i) CHECK(!k.Down(30, 1.5 + 0.033 * i));      // held
    CHECK(k.Down(31, 2));
    k.Up(30);
    CHECK(k.Down(30, 4.85) && !k.Down(30, 5.85));
    CHECK(k.Down(30, 7.1));                                         // its end never came
    CHECK(k.Down(0x11D, 7.2) && k.Down(0x1D, 7.2));                 // right and left Ctrl
}

static void Gate()
{
    Settings s;
    s.Touch.Strength = 61; s.Keys.Strength = 52; s.Keys.Kind = Style::Click; s.Touch.Mouse = true;
    FeedbackGate g;
    auto hit = g.Touch(s, 1);
    CHECK(hit && hit->Effect == EPIHAP_EFFECT_TICK && hit->Strength == 61 && hit->From == Source::Feedback && hit->What == Hit::Kind::Effect);
    CHECK(!g.Touch(s, 1.024) && g.Touch(s, 1.026) && g.Touch(s, 1.052));   // two fingers in a row
    CHECK(!g.Key(s, false, 1.080));                                 // within 30 ms: one hit
    hit = g.Key(s, false, 1.083);
    CHECK(hit && hit->Effect == EPIHAP_EFFECT_CLICK && hit->Strength == 52);
    CHECK(!g.Touch(s, 1.110) && g.Touch(s, 1.115));
    CHECK(!g.Mouse(s, false, 1.135) && g.Mouse(s, false, 1.170));
    CHECK(g.Key(s, false, 1.20) && !g.Key(s, false, 1.21) && g.Key(s, false, 1.22));       // fast typing
    s.Touch.IntervalMs = 200;
    CHECK(!g.Touch(s, 1.360) && g.Touch(s, 1.375));
    s.Touch.IntervalMs = 15;
    CHECK(!g.Touch(s, 1.389) && g.Touch(s, 1.391));
    // Tapping on the touch keyboard: the key comes with the end of the tap.
    g.Fingers(true, 2);
    CHECK(g.Touch(s, 2) && !g.Key(s, true, 2.08));
    g.Fingers(true, 2.1);
    g.Fingers(false, 2.2);
    CHECK(!g.Key(s, true, 2.21) && !g.Key(s, true, 2.34) && !g.Mouse(s, true, 2.3));
    CHECK(g.Key(s, false, 2.25));                                   // a real keyboard at the same time
    CHECK(g.Key(s, true, 2.4));                                     // another program types
    g.Fingers(true, 3);
    s.Touch.On = false;                                             // then the key itself is felt
    CHECK(!g.Touch(s, 3) && g.Key(s, true, 3.08));
    // Switches
    s = {};
    s.Keys.On = false;
    CHECK(!g.Key(s, false, 5) && !g.Mouse(s, false, 5) && g.Touch(s, 5));
    s = {};
    s.Touch.Mouse = true;
    s.Enabled = false;
    CHECK(!g.Key(s, false, 6) && !g.Mouse(s, false, 6) && !g.Touch(s, 6));
}

// --- Music ----------------------------------------------------------------------------------
struct Song {
    double Bpm = 128;
    bool Kick = true, Snare = false, Hat = false, Pad = false, Bass = false;
    double KickLevel = 0.8, PadLevel = 0.05, KickTail = 0.09, Roll = 0, T = 0;    // Roll: strokes a second
    uint32_t Seed = 1;
    float Noise() { Seed = Seed * 1664525 + 1013904223; return static_cast<float>(static_cast<int32_t>(Seed)) / 2147483648.0f; }
    float Next(double rate)
    {
        const double beat = 60 / Bpm, tau = 6.283185307;
        const double k = std::fmod(T, beat), sn = std::fmod(T + beat, 2 * beat), h = std::fmod(T + beat / 2, beat);
        double x = 0;
        if (Kick) x += KickLevel * std::exp(-k / KickTail) * std::sin(tau * (50 * k + 60 * 0.03 * (1 - std::exp(-k / 0.03))));
        if (Snare) x += 0.35 * std::exp(-sn / 0.06) * Noise();
        if (Hat) x += 0.10 * std::exp(-h / 0.02) * Noise();
        if (Roll > 0) x += 0.4 * std::exp(-std::fmod(T, 1 / Roll) / 0.012) * Noise();
        if (Pad) x += PadLevel * (std::sin(tau * 220 * T) + std::sin(tau * 277 * T) + std::sin(tau * 330 * T));
        if (Bass) x += 0.4 * std::sin(tau * 55 * T) * (0.6 + 0.4 * std::sin(tau * 2.1 * T));
        T += 1 / rate;
        return static_cast<float>(x);
    }
};
struct Heard { std::vector<Hit> Hits; };
static Heard Listen(const Settings& s, Song song, float volume, double seconds, double skip = 1.5, int packet = 480, bool packets = true)
{
    auto a = std::make_unique<AudioAnalyzer>();
    MusicHits m;
    Heard heard;
    std::vector<float> data(static_cast<size_t>(packet));
    double last = -1;
    for (double t = 0; t < seconds; t += packet / 48000.0) {
        for (float& x : data) x = volume * song.Next(48000);
        if (packets) a->Push(data.data(), static_cast<uint32_t>(packet), 1, 48000);
        const float dt = static_cast<float>(packet) / 48000;
        auto hit = m.Step(s, a->Analyze(AnalyzerSettings{}, dt), dt);
        if (!hit) continue;
        CHECK(hit->From == Source::Music && hit->Strength >= 1 && hit->Strength <= s.Music.Strength && t - last > 1.0 / s.Music.MaxRate - packet / 48000.0 - 0.001 && t - last > 0.029);
        last = t;
        hit->At = t;
        if (t >= skip) heard.Hits.push_back(*hit);
    }
    return heard;
}

static void MusicSync()
{
    Settings s;
    s.Music.On = true;
    for (const MusicMode mode : {MusicMode::KickPunch, MusicMode::BassPulse, MusicMode::BeatSnap}) {
        s.Music.Mode = mode;
        for (const int punch : {0, 60, 100}) {
            s.Music.Punch = punch;
            // Nothing plays: no packets, zeros, or the hiss of an open line.
            CHECK(Listen(s, {}, 0, 6, 0).Hits.empty() && Listen(s, {}, 1, 3, 0, 480, false).Hits.empty() && Listen(s, {}, 0.0002f, 6, 0).Hits.empty());
        }
    }
    s.Music.Punch = 60;
    s.Music.Mode = MusicMode::KickPunch;
    for (const int punch : {60, 100}) for (const float volume : {1.0f, 0.3f, 0.05f, 0.01f}) for (const double bpm : {90.0, 128.0, 174.0}) for (const int packet : {480, 800}) {
        s.Music.Punch = punch;
        Song song;
        song.Bpm = bpm;
        song.Hat = song.Snare = song.Pad = true;
        const Heard h = Listen(s, song, volume, 11.5, 1.5, packet);
        const double beats = 10 * bpm / 60;
        CHECK(std::fabs(static_cast<double>(h.Hits.size()) - beats) <= 1.5);       // each kick once
        for (const Hit& hit : h.Hits) {
            const double late = std::fmod(hit.At + 0.02, 60 / bpm) - 0.02;
            CHECK(late < 0.045 && hit.Strength > 50 && (hit.Effect == EPIHAP_EFFECT_CLICK || hit.Effect == EPIHAP_EFFECT_HEAVY));
        }
    }
    s.Music.Punch = 60;
    // Kicks deep in a dense mix
    Song dense;
    dense.Pad = dense.Snare = dense.Hat = true;
    dense.PadLevel = 0.15;
    dense.KickLevel = 0.35;
    const size_t deep = Listen(s, dense, 0.5f, 11.5).Hits.size();
    CHECK(deep >= 20 && deep <= 25);
    // A chord that stands still is no rhythm.
    Song pad;
    pad.Kick = false;
    pad.Pad = true;
    for (const int punch : {60, 100}) for (const float volume : {1.0f, 0.05f}) {
        s.Music.Punch = punch;
        CHECK(Listen(s, pad, volume, 15).Hits.empty());
    }
    s.Music.Punch = 60;
    // The bass goes on: only the pulse mode follows.
    Song bass = pad;
    bass.Pad = false;
    bass.Bass = true;
    const size_t still = Listen(s, bass, 0.5f, 8).Hits.size();
    s.Music.Mode = MusicMode::BassPulse;
    CHECK(Listen(s, bass, 0.5f, 8).Hits.size() > still);
    Song full;
    full.Hat = full.Snare = full.Pad = true;
    double before = 0;
    for (const Hit& hit : Listen(s, full, 0.5f, 8).Hits) {          // light ones only close behind another
        CHECK(hit.Effect != EPIHAP_EFFECT_TICK || hit.At - before < 0.085);
        before = hit.At;
    }
    // Snares are light, kicks are not.
    s.Music.Mode = MusicMode::BeatSnap;
    int ticks = 0, clicks = 0;
    for (const Hit& hit : Listen(s, full, 0.5f, 11.5).Hits) (hit.Effect == EPIHAP_EFFECT_TICK ? ticks : clicks)++;
    CHECK(clicks >= 19 && clicks <= 24 && ticks >= 5);
    // A snare waits a moment for the kick below it, and goes alone if there is none.
    for (const bool both : {true, false}) {
        MusicHits m;
        std::vector<unsigned> felt;
        AudioFeatures f;
        for (int i = 0; i < 12; ++i) {                              // 5 ms each
            f.Snare = i == 0 ? 1.0f : f.Snare * 0.9f;
            f.Kick = both && i == 3 ? 1.0f : f.Kick * 0.9f;
            if (const auto hit = m.Step(s, f, 0.005f)) { CHECK(i == 3 || i == 4); felt.push_back(hit->Effect); }
        }
        CHECK(felt == std::vector<unsigned>{both ? EPIHAP_EFFECT_CLICK : EPIHAP_EFFECT_TICK});
    }
    // Drums faster than the limit: Listen() checks the distance.
    Song fast;
    fast.Bpm = 1100;
    for (const MusicMode mode : {MusicMode::KickPunch, MusicMode::BassPulse, MusicMode::BeatSnap}) {
        s.Music.Mode = mode;
        s.Music.Punch = 100;
        CHECK(Listen(s, fast, 1, 6, 1).Hits.size() <= 5 * 25 + 2);
    }
    s.Music.Punch = 60;
    // Rolls: every stroke up to the limit, and as many as allowed above it.
    s.Music.Mode = MusicMode::BeatSnap;
    for (const float volume : {1.0f, 0.05f}) for (const double roll : {8.0, 12.0, 16.0, 20.0, 24.0, 28.0, 45.0}) for (const int limit : {8, 15, 25, 30}) {
        Song drums;
        drums.Kick = false;
        drums.Roll = roll;
        s.Music.MaxRate = limit;
        const double felt = static_cast<double>(Listen(s, drums, volume, 11.5).Hits.size()) / 10, possible = std::min(roll, static_cast<double>(limit));
        if ((roll < 40 && felt < 0.85 * possible) || felt > possible + 0.5) std::printf("roll %.0f/s, limit %d, volume %.2f: %.1f/s\n", roll, limit, static_cast<double>(volume), felt);
        CHECK(felt <= possible + 0.5 && (roll > 40 || felt >= 0.85 * possible));
    }
    s.Music.MaxRate = 25;
    s.Music.Mode = MusicMode::KickPunch;
    for (const double rate : {6.0, 10.0, 14.0, 18.0}) {
        Song kicks;
        kicks.Bpm = 60 * rate;
        if (rate > 8) kicks.KickTail = 0.04;                        // longer ones would melt into one tone
        const Heard h = Listen(s, kicks, 0.5f, 11.5);
        if (std::fabs(static_cast<double>(h.Hits.size()) - 10 * rate) > rate) std::printf("kicks %.0f/s: %zu in 10 s\n", rate, h.Hits.size());
        CHECK(std::fabs(static_cast<double>(h.Hits.size()) - 10 * rate) <= rate);
        // Close hits are short ones.
        for (const Hit& hit : h.Hits) CHECK(rate < 7 ? hit.Effect != EPIHAP_EFFECT_THUD : rate < 13 ? hit.Effect == EPIHAP_EFFECT_CLICK : hit.Effect == EPIHAP_EFFECT_TICK || (rate < 15 && hit.Effect == EPIHAP_EFFECT_CLICK));
    }
    s.Music.Strength = 10;
    CHECK(!Listen(s, full, 1, 4).Hits.empty());                     // Listen() checks the strength
}

// --- Player ---------------------------------------------------------------------------------
struct FakeDevice : IDevice {
    bool Present = true, IsOpen = false;
    int Opens = 0, Polls = 0;
    DevResult Answer = DevResult::Ok;
    std::vector<Hit> Sent;
    bool Open() override { ++Opens; return IsOpen = Present; }
    void Close() override { IsOpen = false; }
    DevResult Status(DevStatus* s) override { CHECK(IsOpen); ++Polls; s->Plays = static_cast<uint32_t>(Sent.size()); return Present ? DevResult::Ok : DevResult::Gone; }
    DevResult Send(const Hit& h) override
    {
        CHECK(IsOpen);
        if (!Present) return DevResult::Gone;
        Sent.push_back(h);
        return Answer;
    }
};
static Hit Make(Source from, double at, unsigned effect = EPIHAP_EFFECT_CLICK, int strength = 100)
{
    Hit h;
    h.From = from; h.At = at; h.Effect = effect; h.Strength = strength;
    return h;
}

static void Waiting()
{
    Mailbox m;
    Hit h;
    CHECK(!m.Take(&h));
    m.Put(Make(Source::Feedback, 1));
    m.Put(Make(Source::Music, 2));                                  // does not push a finger away
    CHECK(m.Take(&h) && h.From == Source::Feedback && !m.Full());
    m.Put(Make(Source::Music, 3));
    m.Put(Make(Source::Feedback, 4));
    m.Put(Make(Source::Feedback, 5));                               // the newest counts
    CHECK(m.Take(&h) && h.At == 5 && !m.Take(&h));
    m.Put(Make(Source::Tester, 6));
    m.Put(Make(Source::Feedback, 7));
    CHECK(m.Take(&h) && h.At == 6);
}

static void Playing()
{
    FakeDevice d;
    Player p(d);
    p.Idle(false, 1);
    CHECK(d.IsOpen && d.Polls == 0 && p.State(1).Connected);
    p.Idle(true, 1.1); p.Idle(true, 1.2); p.Idle(true, 1.4);
    CHECK(d.Polls == 2);
    p.Play(Make(Source::Feedback, 2), 2.01);
    CHECK(d.Sent.size() == 1 && p.State(2.1).Hits == 1 && p.State(2.1).LastStrength == 100);
    p.Play(Make(Source::Music, 2.02), 2.03);                        // right after a finger
    p.Play(Make(Source::Feedback, 2), 2.2);                         // too old
    CHECK(d.Sent.size() == 1 && p.State(2.2).Skipped == 2);
    p.Play(Make(Source::Music, 2.2), 2.2);
    CHECK(d.Sent.size() == 2);
    // Thirty hard hits a second for 20 s: they get lighter, but none is left out, and the budget of the
    // driver is never exceeded. This guard stands for the driver.
    double t = 10;
    haptics::DutyGuard driver;
    const auto send = [&](Source from, unsigned effect, int strength) {
        const size_t before = d.Sent.size();
        p.Play(Make(from, t, effect, strength), t);
        if (d.Sent.size() == before) return false;
        const Hit& h = d.Sent.back();
        haptics::Plan plan;
        CHECK(h.Strength >= 1 && h.Strength <= strength && haptics::MakeEffect(h.Effect, static_cast<uint32_t>(h.Strength), 0, &plan) == haptics::PlanError::None);
        CHECK(driver.WaitUs(plan, static_cast<uint64_t>(t * 1e6)) == 0);
        driver.Charge(plan, static_cast<uint64_t>(t * 1e6));
        return true;
    };
    int count[3] = {}, jump = 0;
    Hit last;
    last.Effect = EPIHAP_EFFECT_HEAVY;
    for (int i = 0; i < 600; ++i, t += 1 / 30.0) {
        CHECK(send(Source::Music, EPIHAP_EFFECT_HEAVY, 100));
        const Hit now = d.Sent.back();
        CHECK(now.Effect <= EPIHAP_EFFECT_HEAVY && p.State(t).Heat <= 85);
        ++count[now.Effect];
        if (i > 100) { CHECK(now.Effect == last.Effect); jump = std::max(jump, std::abs(now.Strength - last.Strength)); }     // settled: no up and down
        last = now;
    }
    CHECK(count[EPIHAP_EFFECT_HEAVY] > 3 && jump <= 5 && last.Strength >= 50 && last.Strength < 90);
    // There is room for the fingers, also for strong ones, and they do not break off either.
    CHECK(send(Source::Feedback, EPIHAP_EFFECT_THUD, 100) && d.Sent.back().Effect == EPIHAP_EFFECT_THUD);
    for (int i = 0; i < 400; ++i, t += 0.035) CHECK(send(Source::Feedback, EPIHAP_EFFECT_THUD, 100) && p.State(t).Heat <= 100);
    CHECK(p.State(t).Heat > 90);
    // The music goes on softly even then.
    t += 0.05;
    CHECK(send(Source::Music, EPIHAP_EFFECT_CLICK, 100) && d.Sent.back().Effect == EPIHAP_EFFECT_TICK && d.Sent.back().Strength < 100);
    CHECK(p.State(t + 10).Heat == 0);
    t += 10;
    CHECK(send(Source::Music, EPIHAP_EFFECT_HEAVY, 100) && d.Sent.back().Effect == EPIHAP_EFFECT_HEAVY);      // cool again
    // Blocked: quiet for a while, but the tester may always ask.
    t += 20;
    d.Sent.clear();
    d.Answer = DevResult::Denied;
    for (int i = 0; i < 40; ++i) p.Play(Make(Source::Feedback, t + i * 0.1), t + i * 0.1);
    CHECK(d.Sent.size() == 1 && p.State(t).LastResult == DevResult::Denied);
    p.Play(Make(Source::Tester, t + 4), t + 4);
    CHECK(d.Sent.size() == 2);
    d.Answer = DevResult::Ok;
    p.Play(Make(Source::Tester, t + 4.5), t + 4.5);
    p.Play(Make(Source::Feedback, t + 5), t + 5);
    CHECK(d.Sent.size() == 4 && p.State(t).LastResult == DevResult::Ok);
    d.Answer = DevResult::Busy;
    p.Play(Make(Source::Feedback, t + 6), t + 6);
    p.Play(Make(Source::Feedback, t + 6.1), t + 6.1);
    p.Play(Make(Source::Feedback, t + 6.3), t + 6.3);
    CHECK(d.Sent.size() == 6);
    // Gone and back
    d.Answer = DevResult::Ok;
    d.Present = false;
    t += 20;
    p.Play(Make(Source::Feedback, t), t);
    CHECK(!d.IsOpen && !p.State(t).Connected);
    const int opens = d.Opens;
    for (int i = 0; i < 30; ++i) p.Idle(true, t + i * 0.1);
    CHECK(d.Opens - opens <= 2);
    d.Present = true;
    p.Play(Make(Source::Tester, t + 3.1), t + 3.1);                 // opens at once
    CHECK(d.IsOpen && d.Sent.back().From == Source::Tester);
    Hit stop = Make(Source::Tester, t + 4);
    stop.What = Hit::Kind::Stop;
    const uint32_t hits = p.State(t + 4).Hits;
    p.Play(stop, t + 4);
    CHECK(d.Sent.back().What == Hit::Kind::Stop && p.State(t + 4).Hits == hits);
    Hit buzz = Make(Source::Tester, t + 5);
    buzz.What = Hit::Kind::Buzz;
    buzz.Ms = 200;
    p.Play(buzz, t + 5);
    CHECK(d.Sent.back().Ms == 200 && p.State(t + 5).Hits == hits + 1);
}

int main()
{
    SettingsFile();
    Touches();
    Keys();
    Gate();
    Waiting();
    Playing();
    MusicSync();
    std::printf("studio_test: %d checks\n", g_checks);
}

// SPDX-License-Identifier: MIT
//
// Everything the user can set, and its JSON form. One function lists all fields for reading
// and writing, so the two cannot differ. Reading clamps every number and skips what is missing.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winioctl.h>
#include "../epihaptics_ioctl.h"
#include "json.hxx"
#include <algorithm>
#include <iterator>
#include <string>

namespace epi {
namespace studio {

enum class Style { Tick, Click, Thud, Count };
enum class MusicMode { KickPunch, BassPulse, BeatSnap, Count };
inline constexpr const char* kStyleNames[] = {"tick", "click", "thud"};
inline constexpr const char* kMusicNames[] = {"kickPunch", "bassPulse", "beatSnap"};
static_assert(std::size(kStyleNames) == static_cast<size_t>(Style::Count) && std::size(kMusicNames) == static_cast<size_t>(MusicMode::Count), "names");
constexpr unsigned EffectOf(Style s) { return s == Style::Tick ? EPIHAP_EFFECT_TICK : s == Style::Click ? EPIHAP_EFFECT_CLICK : EPIHAP_EFFECT_THUD; }

struct Settings {
    bool Enabled = true;                        // everything that plays in the background
    struct { bool On = true; int Strength = 60; Style Kind = Style::Tick; int IntervalMs = 25; bool Mouse = false; } Touch;
    struct { bool On = true; int Strength = 50; Style Kind = Style::Tick; } Keys;
    struct { bool On = false; int Strength = 80; int Punch = 60; int MaxRate = 25; MusicMode Mode = MusicMode::KickPunch; } Music;
    struct { int Strength = 100; } Tester;
    struct { bool Tray = true; int Language = 0; } App;     // language 0: system, 1: English, 2: Japanese
};

namespace detail {

class Writer {
public:
    Json Out = Json::Obj();
    void Int(const char* n, const int& v, int, int) { Out.Set(n, Json::Num(v)); }
    void Flag(const char* n, const bool& v) { Out.Set(n, Json::Bool(v)); }
    template <class E, size_t N> void Name(const char* n, const E& v, const char* const (&names)[N]) { Out.Set(n, Json::Str(names[static_cast<size_t>(v)])); }
    template <class F> void Group(const char* n, F f) { Writer w; f(w); Out.Set(n, std::move(w.Out)); }
};

class Reader {
public:
    explicit Reader(const Json* in) : in_(in) {}
    void Int(const char* n, int& v, int lo, int hi)
    {
        if (const Json* j = Get(n, Json::Type::Number)) v = static_cast<int>(std::clamp(std::floor(j->Number + 0.5), static_cast<double>(lo), static_cast<double>(hi)));
    }
    void Flag(const char* n, bool& v) { if (const Json* j = Get(n, Json::Type::Bool)) v = j->Number != 0; }
    template <class E, size_t N> void Name(const char* n, E& v, const char* const (&names)[N])
    {
        if (const Json* j = Get(n, Json::Type::String))
            for (size_t i = 0; i < N; ++i) if (j->String == names[i]) v = static_cast<E>(i);
    }
    template <class F> void Group(const char* n, F f) { Reader r(Get(n, Json::Type::Object)); f(r); }

private:
    const Json* Get(const char* n, Json::Type type) const
    {
        const Json* j = in_ ? in_->Find(n) : nullptr;
        return j && j->Kind == type ? j : nullptr;
    }
    const Json* in_;
};

template <class V, class S>
void Fields(V& v, S& s)
{
    v.Flag("enabled", s.Enabled);
    v.Group("touch", [&](auto& g) {
        g.Flag("on", s.Touch.On); g.Int("strength", s.Touch.Strength, 1, 100); g.Name("style", s.Touch.Kind, kStyleNames);
        g.Int("intervalMs", s.Touch.IntervalMs, 15, 250); g.Flag("mouse", s.Touch.Mouse);
    });
    v.Group("keyboard", [&](auto& g) { g.Flag("on", s.Keys.On); g.Int("strength", s.Keys.Strength, 1, 100); g.Name("style", s.Keys.Kind, kStyleNames); });
    v.Group("music", [&](auto& g) {
        g.Flag("on", s.Music.On); g.Int("strength", s.Music.Strength, 1, 100); g.Int("punch", s.Music.Punch, 0, 100);
        g.Int("maxRate", s.Music.MaxRate, 8, 30); g.Name("mode", s.Music.Mode, kMusicNames);
    });
    v.Group("tester", [&](auto& g) { g.Int("strength", s.Tester.Strength, 1, 100); });
    v.Group("app", [&](auto& g) { g.Flag("tray", s.App.Tray); g.Int("language", s.App.Language, 0, 2); });
}

} // namespace detail

inline std::string SaveJson(const Settings& s)
{
    detail::Writer w;
    w.Out.Set("format", Json::Str("EpiHapticsStudio"));
    w.Out.Set("version", Json::Num(2));
    detail::Fields(w, s);
    return w.Out.Write();
}

// Changes only what the file contains. *s stays as it is if the text is no file of this program.
inline bool LoadJson(const std::string& text, Settings* s)
{
    Json root;
    if (!Json::Parse(text, &root)) return false;
    const Json* format = root.Find("format");
    if (!format || format->String != "EpiHapticsStudio") return false;
    detail::Reader r(&root);
    detail::Fields(r, *s);
    // Version 1 wrote its default of 45 ms into every file. Who never touched it gets the new one.
    const Json* version = root.Find("version");
    if (s->Touch.IntervalMs == 45 && (!version || version->Number < 2)) s->Touch.IntervalMs = Settings().Touch.IntervalMs;
    return true;
}

} // namespace studio
} // namespace epi

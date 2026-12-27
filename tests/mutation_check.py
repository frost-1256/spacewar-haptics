# SPDX-License-Identifier: MIT
"""Puts deliberate bugs into copies of the sources and expects a host test to notice each one.

    python mutation_check.py [NAME | A-B] [--jobs N]     one at a time and at idle priority by default; needs the EWDK, like build_host_tests.cmd; only the bugs for the
                                              test NAME, or those with the numbers A to B
"""
import concurrent.futures
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
ARB, PLAN, REG, HW, DRV, CLI = ("src/core/spmi_arb.hxx", "src/core/play_plan.hxx", "src/core/pm8350b.hxx", "src/core/haptics_hw.hxx",
                               "src/driver/driver.cxx", "src/cli/cli_logic.hxx")
SET, FEEL, PLAY, BEAT, SOUND, VIEW, AUTO = (f"src/studio/{name}.hxx" for name in
                                            ("settings", "feedback", "player", "music_hits", "audio_analysis", "view", "autostart"))
BUS, HAP, DRIVER, TOOL, STUDIO, WINDOW = "spmi_test", "haptics_test", "driver_test", "cli_test", "studio_test", "studio_ui_test"
MUTATIONS = [
    # Arbiter: map, ownership, transactions
    (ARB, "version >> 28 == 5", "version >> 28 >= 5", BUS),
    (ARB, "io_.Core32(kCoreApidMap + 4 * apid)", "io_.Core32(kCoreApidMap + 4 * (apid ^ 1))", BUS),
    (ARB, "kCnfgOwner = 0x700", "kCnfgOwner = 0x704", BUS),
    (ARB, "word >> 8 & 0xFFF", "word >> 8 & 0x7FF", BUS),
    (ARB, "return word & 7;", "return word & 3;", HAP),
    (ARB, "apid * 0x80; }", "apid * 0x100; }", DRIVER),
    (ARB, "return apid * 0x10000; }", "return apid * 0x1000; }", DRIVER),
    (ARB, "apid < kMaxApids; ++apid", "apid < kMaxApids - 1; ++apid", BUS),
    (ARB, "|| (owner == kEe && p.Owner != kEe)", "", BUS),
    (ARB, "slot != kBoost && apid", "apid", BUS),
    (ARB, "<< 27 |", "<< 28 |", BUS),
    (ARB, "(bytes - 1) & 7", "bytes & 7", BUS),
    (ARB, "slot >= kBoost || !Fits", "!Fits", BUS),
    (ARB, "reg + bytes <= 0x100", "reg + bytes <= 0x101", BUS),
    (ARB, "allowed_ && !veto()", "!veto()", BUS),
    (ARB, "allowed_ && !veto()", "allowed_", HAP),
    (ARB, "if ((raw & kStatusDenied) != 0) return SpmiStatus::Denied;", "", BUS),
    (ARB, "if ((raw & kStatusFailure) != 0) return SpmiStatus::Failure;", "", BUS),
    (ARB, "if ((raw & kStatusDropped) != 0) return SpmiStatus::Dropped;", "", BUS),
    (ARB, "kPollLimitUs = 1000", "kPollLimitUs = 5000", BUS),
    (ARB, "[slot] = true;\n        return SpmiStatus::Timeout;", "[slot] = false;\n        return SpmiStatus::Timeout;", BUS),
    (ARB, "!= SpmiStatus::Timeout || force)", "!= SpmiStatus::Timeout)", BUS),
    (ARB, "return SpmiStatus::BadStatus;\n        bool& stuck", "{}\n        bool& stuck", BUS),
    (ARB, "if (bytes > 4) io_.ChanWrite32", "if (bytes > 5) io_.ChanWrite32", BUS),
    # Registers
    (REG, "kCfgId = 0x150A", "kCfgId = 0x1509", HAP),
    (REG, "kPtnId = 0x150B", "kPtnId = 0x150C", HAP),
    (REG, "kBoostId = 0x3101", "kBoostId = 0x3102", DRIVER),
    (REG, "kVmaxStepMv = 50", "kVmaxStepMv = 32", HAP),
    (REG, "kDrvWfMask = 0x13", "kDrvWfMask = 0x03", HAP),
    (REG, "kBrakeClosedLoopSine = 0x41", "kBrakeClosedLoopSine = 0x01", HAP),
    (REG, "kCalRcAuto = 0x04", "kCalRcAuto = 0x08", HAP),
    (REG, "{0xFF, 0x3F, 0x1F, 0,", "{0xFF, 0x1F, 0x3F, 0,", HAP),
    (REG, "kDirectPlay = 0x26", "kDirectPlay = 0x24", HAP),
    (REG, "kV2Rate = 0x24", "kV2Rate = 0x22", HAP),
    (REG, "kForceVregReady = 0x01", "kForceVregReady = 0x02", HAP),
    (REG, "reg < ptn::kPattern1 + 24)", "reg < ptn::kPattern1 + 23)", HAP),
    # Limits
    (PLAN, "kDirectMaxMv = 1270", "kDirectMaxMv = 1300", HAP),
    (PLAN, "kDirectMaxMs = 2000", "kDirectMaxMs = 3000", HAP),
    (PLAN, "kShortMv = 3600", "kShortMv = 3700", HAP),
    (PLAN, "kAbsoluteMaxMv = 9150", "kAbsoluteMaxMv = 9200", HAP),
    (PLAN, "kBoostedMaxUs = 50000", "kBoostedMaxUs = 60000", HAP),
    (PLAN, "kBoostedRestFactor = 20", "kBoostedRestFactor = 2", HAP),
    (PLAN, "kShortMaxUs = 500000", "kShortMaxUs = 520000", HAP),
    (PLAN, "now > lastEnd_ ? now - lastEnd_ : 0", "now - lastEnd_", HAP),
    (PLAN, "if (net > kCapacity) return ~0ull;", "", HAP),
    (PLAN, "level_ = LevelAt(now) + Heat(plan);", "level_ = LevelAt(now);", HAP),
    (PLAN, "if (plan.VmaxMv > kDirectMaxMv) return PlanError::Voltage;", "", HAP),
    (PLAN, "{0x17F, kT}, {0x15F, kT}", "{0x15F, kT}, {0x17F, kT}", HAP),
    (PLAN, "count > kFifoMaxSamples ||", "", DRIVER),
    (PLAN, "case kTx8: return kLraPeriodUs * 8;", "case kTx8: return kLraPeriodUs * 4;", HAP),
    # Gate and sequence
    (HW, "arb_.AllowWrites(blocked == 0);", "arb_.AllowWrites(true);", HAP),
    (HW, "else if (p.OwnedEntries == 0) blocked |= kBlockOwner;", "", HAP),
    (HW, "else if (p.OwnedEntries > 1) blocked |= kBlockAmbiguous;", "", HAP),
    (HW, "if (ids_[kCfg] != kCfgId) blocked |= kBlockCfgId;", "", HAP),
    (HW, "if (expected == 0) return kBlockBadOverride;", "if (expected == 0) return 0;", HAP),
    (HW, "if (type == 0 || type == 0xFF) return mismatch;", "", HAP),
    (HW, "revisions_[kBoost] > 1) blocked |= kBlockRevision;", "false) blocked |= kBlockRevision;", HAP),
    (HW, "if (!IsVersion5(version_)) return kBlockVersion;", "", HAP),
    (HW, "            blocked = Ownership(now);\n", "", HAP),
    (HW, "now[slot].Apid != found_[slot].Apid", "false", HAP),
    (HW, "if (!WriteListed(slot, reg + i)) return", "if (WriteListed(slot, reg + i)) return", HAP),
    (HW, "return HwError::ForeignPlay;", "{}", HAP),
    (HW, "&& vmax > 5000) vmax = 5000;", "&& vmax > 9999) vmax = 5000;", HAP),
    (HW, "return drives && killed_ != 0;", "return false;", HAP),
    (HW, "(void)io_.Exchange(&killed_, 0);", "", HAP),
    (HW, "(playNow & cfg::kPlayEnable) == 0;", "true;", HAP),
    (HW, "if (emergency || !off) off = Disable() && off;", "if (emergency) off = Disable() && off;", HAP),
    (HW, "if (emergency || !off) off = Disable() && off;", "off = Disable() && off;", HAP),
    (HW, "(void)Stop(true);", "(void)Stop();", HAP),
    (HW, "if (!emergency && WaitBoostIdle() != HwError::None)", "if (false)", HAP),
    (HW, "slot == kBoost) blocked |= p.MapEntries > 1", "false) blocked |= p.MapEntries > 1", HAP),
    (HW, "slot == kBoost) blocked |= p.MapEntries > 1", "slot >= kPtn) blocked |= p.MapEntries > 1", HAP),
    (HW, "p.MapEntries > 1 ? static_cast<uint32_t>(kBlockAmbiguous) : 0u", "0u", HAP),
    (HW, "(follow & boost::kFollowEnable) == 0", "false", HAP),
    (HW, "id == expected ? 0 : mismatch", "0", HAP),
    (HW, "plan.Src == kSrcFifo || (enable & cfg::kEnable) == 0", "plan.Src == kSrcFifo", HAP),
    (HW, "plan.Src == kSrcFifo || (enable & cfg::kEnable) == 0", "(enable & cfg::kEnable) == 0", HAP),
    (HW, "if (error != HwError::None) {\n            (void)Stop();", "if (error != HwError::None) {", HAP),
    (HW, "(fault & cfg::kFaultShort) != 0", "false", HAP),
    (HW, "io_.NowUs() - begin > kBoostWaitUs", "io_.NowUs() - begin > 5 * kBoostWaitUs", HAP),
    (HW, "if (fill != 0) return HwError::FifoNotEmpty;", "if (fill == 0) return HwError::FifoNotEmpty;", HAP),
    (HW, "EncodePeriod(kLraPeriodUs, true)", "EncodePeriod(kLraPeriodUs, false)", HAP),
    (HW, "static_cast<uint8_t>(sample << 1)", "sample", HAP),
    (HW, "if (brake_ && !IsKilled()", "if (false && !IsKilled()", HAP),
    (HW, "const HwError check = Check(plan);\n        if (check != HwError::None) return check;", "", HAP),
    # Driver and watchdog
    (DRV, "        ArmBackstop(context, plan.DriveUs / 1000 + kBackstopMarginMs);\n", "", DRIVER),
    (DRV, "ArmBackstop(context, plan.DriveUs / 1000 + kBackstopMarginMs);", "ArmBackstop(context, 60000);", DRIVER),
    (DRV, "ArmStopTimer(context, context->Hw.StartUs() + plan.DriveUs);", "{}", DRIVER),
    (DRV, "context->Hw.Kill();\n    InterlockedIncrement", "InterlockedIncrement", DRIVER),
    (DRV, "if (now < context->DeadlineUs)", "if (false)", DRIVER),
    (DRV, "        ArmStopTimer(context, context->Io.NowUs() + kStopRetryMs * 1000);\n", "", DRIVER),
    (DRV, "if (!context->Hw.Stop()) context->Hw.Kill();", "", DRIVER),
    (DRV, "    (void)WdfTimerStop(context->StopTimer, TRUE);       // its callback needs HwLock\n", "", DRIVER),
    (DRV, "    context->Io.Unmap();\n", "", DRIVER),
    (DRV, "    context->Hw.PowerDown(); ", "    ", DRIVER),
    (DRV, "error = context->Hw.Check(plan);", "error = HwError::None;", DRIVER),
    (DRV, "(A;;GRGW;;;IU)\"", "(A;;GRGW;;;WD)\"", DRIVER),
    (DRV, "(A;;GRGW;;;IU)\"", "\"", DRIVER),
    (HW, "if (blocked_ != 0) return Probe(expected, nullptr) == 0 ? HwError::None : HwError::Gate;", "if (blocked_ != 0) return HwError::Gate;", DRIVER),
    (DRV, "attributes.ExecutionLevel = WdfExecutionLevelPassive;\n    status = WdfTimerCreate", "status = WdfTimerCreate", DRIVER),
    (DRV, "L\"BoostId\"", "L\"PatternId\"", DRIVER),
    (DRV, "if (value != 0) *id", "*id", DRIVER),
    (DRV, "MapPages(kCorePhys, kCoreBytes, PAGE_READONLY)", "MapPages(kCorePhys, kCoreBytes, PAGE_READWRITE)", DRIVER),
    (DRV, "    context->Hw.PowerUp();", "    context->Hw.PowerUp(); (void)context->Hw.Probe({0, 0}, nullptr);", DRIVER),
    # Command line
    (CLI, "1, 2000, &r.Ms", "1, 20000, &r.Ms", TOOL),
    (CLI, "return next == argc ? r : usage;", "return r;", TOOL),
    (CLI, "return result >= low;", "return true;", TOOL),
    (CLI, "r.Effect += EPIHAP_EFFECT_DTS0;", "", TOOL),
    (CLI, "blocked == 0 ? \"SAFE", "blocked != 0 ? \"SAFE", TOOL),
    # Studio
    (SET, 'g.Flag("mouse", s.Touch.Mouse);', "", STUDIO),
    (SET, 'format->String != "EpiHapticsStudio"', "false", STUDIO),
    (FEEL, "if (down_.count(id)) continue;", "", STUDIO),
    (FEEL, "now - end->second >= bounce) ++fresh", "true) ++fresh", STUDIO),
    (FEEL, "if (!seen_.count(id)) Release(id, now);", "", STUDIO),
    (FEEL, "count == 0 && left_ > 0", "count == 0", STUDIO),
    (FEEL, "if (now - lastReport_ > kForgetSeconds) down_.clear();", "", STUDIO),
    (FEEL, "const bool fresh = now - last > kForgetSeconds;", "const bool fresh = true;", STUDIO),
    (FEEL, "void Up(uint32_t key) { Slot(key) = -1e9; }", "void Up(uint32_t) {}", STUDIO),
    (FEEL, "!s.Keys.On || (injected && ByFinger(s, now))", "!s.Keys.On", STUDIO),
    (FEEL, "return s.Touch.On && (fingers_", "return (fingers_", STUDIO),
    (FEEL, "if (!s.Enabled || !s.Keys.On", "if (!s.Keys.On", STUDIO),
    (PLAY, "hit.From < hit_.From", "false", STUDIO),
    (PLAY, "now - hit.At > kStaleSeconds", "false", STUDIO),
    (PLAY, "now - lastFeedback_ < kFeedbackSeconds", "false", STUDIO),
    (PLAY, "pausedUntil_ = now + 5;", "pausedUntil_ = now;", STUDIO),
    (PLAY, "if (now - openedAt_ < kReopenSeconds) return false;", "", STUDIO),
    (BEAT, "static_cast<float>(s.Music.Strength) *", "100 *", STUDIO),
    (SOUND, "const bool open = now[kAll] > gate;", "const bool open = true;", STUDIO),
    (SET, 'g.Int("intervalMs", s.Touch.IntervalMs, 15, 250)', 'g.Int("intervalMs", s.Touch.IntervalMs, 0, 250)', STUDIO),
    (SET, "version->Number < 2", "true", STUDIO),
    (FEEL, "kind != lastKind_ ? kMergeSeconds", "true ? kMergeSeconds", STUDIO),
    (FEEL, "kind != lastKind_ ? kMergeSeconds", "kind != lastKind_ ? 0", STUDIO),
    (PLAY, "if (!tester && !Ease(&hit, &plan, us))", "if (false)", STUDIO),
    (PLAY, "kMusicHeat = 85", "kMusicHeat = 95", STUDIO),
    (PLAY, "hit->Strength -= hit->Strength * over", "hit->Strength -= 0 * over", STUDIO),
    (PLAY, "if (hit->What != Hit::Kind::Effect) return false;", "return false;", STUDIO),
    (PLAY, "if (duty_.WaitUs(plan, us) != 0) return false;", "", STUDIO),
    (PLAY, "return cost <= leak ||", "return", STUDIO),
    (BEAT, "std::max(kMinGap, 1.0f / static_cast<float>(std::max(s.Music.MaxRate, 1)))", "kMinGap", STUDIO),
    (BEAT, "since_ = rest > 0 && rest < dt ? rest : 0;", "since_ = 0;", STUDIO),
    (BEAT, "now > Last + 0.08f && now >= needed", "now >= needed", STUDIO),
    (BEAT, "kSameKick = 0.045f", "kSameKick = 0.0f", STUDIO),
    (BEAT, "if (Held != 0 && Age > kKeep) Held = 0;", "if (Age > 0.005f) Held = 0;", STUDIO),
    (BEAT, "snap_.Age < kSnapWait", "false", STUDIO),
    (BEAT, "if (since_ < kShortestBelow) effect = EPIHAP_EFFECT_TICK;\n        else if", "if", STUDIO),
    (SOUND, "if (!leakage) hit[b] =", "if (false) hit[b] =", STUDIO),
    (SOUND, "climb >= (b == kLow ? 0.40f : 0.28f) * f.Quick", "true", STUDIO),
    (VIEW, "&s_->Music.MaxRate, 8, 30", "&s_->Music.MaxRate, 25, 30", WINDOW),
    (VIEW, "h.Strength = s_->Tester.Strength;", "h.Strength = 100;", WINDOW),
    (VIEW, "Play(Hit::Kind::Stop, 0);", "Play(Hit::Kind::Buzz, 0);", WINDOW),
    (VIEW, "out_.AutoStart = true;", ";", WINDOW),
    # Never add a bug here that could make Autostart open HKCU.
    (AUTO, "== CSTR_EQUAL && !Refused(root.Key)", "== CSTR_EQUAL", WINDOW),
    (AUTO, 'L"\\"" + program + L"\\" --tray"', 'program + L" --tray"', WINDOW),
]

def build_environment():
    """The variables that the EWDK sets, once for all tests."""
    ewdk = os.environ.get("EWDK", "H:")
    script = f'call "{ewdk}\\BuildEnv\\SetupBuildEnv.cmd" amd64 >nul 2>&1 & set'
    result = subprocess.run(f'cmd /d /c "{script}"', capture_output=True, text=True, errors="replace", stdin=subprocess.DEVNULL,
                            creationflags=subprocess.IDLE_PRIORITY_CLASS)
    env = dict(line.split("=", 1) for line in result.stdout.splitlines() if "=" in line[1:] and not line.startswith("="))
    return {**env, "EPI_BUILD_ENV": "1", "_CL_": "/WX-"}    # a bug may cause a warning


def run(index):
    path, old, new, test = MUTATIONS[index]
    with tempfile.TemporaryDirectory(prefix=f"epihaptics_{index}_", ignore_cleanup_errors=True) as work:
        for part in ("src", "tests"):
            shutil.copytree(ROOT / part, pathlib.Path(work) / part)
        target = pathlib.Path(work) / path
        text = target.read_text(encoding="utf-8")
        if text.count(old) < 1:
            return index, "PATTERN NOT FOUND"
        target.write_text(text.replace(old, new, 1), encoding="utf-8")
        try:
            result = subprocess.run(["cmd", "/c", str(pathlib.Path(work) / "tests" / "build_host_tests.cmd"), test],
                                    env=ENVIRONMENT, stdin=subprocess.DEVNULL,
                                    capture_output=True, text=True, errors="replace", timeout=300, creationflags=subprocess.IDLE_PRIORITY_CLASS)
        except subprocess.TimeoutExpired:
            return index, "noticed (timeout)"
        if result.returncode == 0:
            return index, "SURVIVED"
        lines = [l for l in (result.stdout + result.stderr).splitlines() if "FAIL" in l or "error" in l or "ERROR: AddressSanitizer" in l]
        if not lines:                       # for example killed from outside: that proves nothing
            return index, f"NO REASON GIVEN, exit code {result.returncode}"
        if any(": error C" in l or "fatal error" in l for l in lines):
            return index, "DOES NOT COMPILE: " + lines[0][-120:]
        return index, "noticed: " + lines[0].split("\\")[-1]


def main():
    global ENVIRONMENT
    ENVIRONMENT = build_environment()
    arguments = sys.argv[1:]
    jobs = 1
    if "--jobs" in arguments:
        at = arguments.index("--jobs")
        jobs = int(arguments[at + 1])
        del arguments[at:at + 2]
    only = arguments[0] if arguments else ""
    if only and only[0].isdigit():
        first, last = (int(n) for n in only.split("-"))
        chosen = [i for i in range(len(MUTATIONS)) if first <= i + 1 <= last]
    else:
        chosen = [i for i, m in enumerate(MUTATIONS) if not only or m[3] == only]
    bad = 0
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        for index, outcome in pool.map(run, chosen):
            path, old, _, _ = MUTATIONS[index]
            if not outcome.startswith("noticed"):
                bad += 1
            print(f"{index + 1:2} {path.split('/')[-1]:15} {' '.join(old.split())[:60]:60} {outcome}", flush=True)
    print(f"{len(chosen) - bad} of {len(chosen)} deliberate bugs noticed")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())

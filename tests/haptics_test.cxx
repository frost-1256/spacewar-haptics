// SPDX-License-Identifier: MIT
//
// haptics_hw.hxx and play_plan.hxx on the model of the PMIC.
#include "model_io.hxx"
#include <memory>
using namespace epi::haptics;

constexpr ExpectedIds kIds = {0x150B, 0x3101};

struct Rig {
    Board B;
    ModelIo Io{B};
    HapticsHw<ModelIo> Hw{Io};
    Rig() { Hw.PowerUp(); }
    HwError Play(const Plan& p) { return Hw.Play(p, kIds); }
    std::vector<uint8_t> Last(int slot, uint32_t reg) const
    {
        for (size_t i = B.Log.size(); i-- > 0;)
            if (B.Log[i].Slot == slot && B.Log[i].Reg == reg) return B.Log[i].Data;
        return {};
    }
    bool Wrote(int slot, uint32_t reg) const { return !Last(slot, reg).empty(); }
};
static Plan Direct(uint32_t ms, uint32_t strength = 100) { Plan p; CHECK(MakeDirect(ms, strength, &p) == PlanError::None); return p; }
static Plan Preset(uint32_t e, uint32_t strength = 100, uint32_t mv = 0) { Plan p; CHECK(MakeEffect(e, strength, mv, &p) == PlanError::None); return p; }
static Plan Fifo(std::vector<int8_t> s, uint32_t rate, uint32_t mv = 0, uint32_t strength = 100)
{
    Plan p;
    CHECK(MakeFifo(s.data(), static_cast<uint32_t>(s.size()), rate, mv, strength, &p) == PlanError::None);
    return p;
}

static void ProbeOnlyReads()
{
    Rig r;
    r.B.WritesForbidden = true;
    for (uint32_t i = 8; i < 256; ++i) r.B.Regs[Board::PTN][i] = static_cast<uint8_t>(255 - i);
    auto dump = std::make_unique<RegisterDump>();
    CHECK(r.Hw.Blocked() == kBlockNotProbed);
    CHECK(r.Hw.Probe(kIds, dump.get()) == 0 && r.Hw.Blocked() == 0);
    CHECK(r.B.SpmiWrites == 0 && r.Hw.BusCounters().Writes == 0 && r.B.Starts == 0);
    CHECK(dump->Valid[0] == ~0u && dump->Valid[1] == ~0u && dump->Valid[2] == ~0u);
    CHECK(memcmp(dump->Data[kPtn], r.B.Regs[Board::PTN], 256) == 0 && dump->Data[kCfg][5] == 0x0A);
    CHECK(r.Hw.Id(kCfg) == 0x150A && r.Hw.Id(kPtn) == 0x150B && r.Hw.Id(kBoost) == 0x3101 && r.Hw.Revision(kCfg) == 0x200);
    CHECK(r.Hw.Found(kBoost).Owner == 3 && r.Hw.Found(kBoost).OwnedEntries == 0);   // read-only: fine
    CHECK(r.Hw.Probe({}, nullptr) == 0);                    // the built-in IDs
    r.Hw.PowerDown();
    CHECK(r.Hw.Probe(kIds, dump.get()) == kBlockNotProbed);
}

// Every reason alone closes the gate: no play, no stop, no write at all.
static void GateFailsClosed()
{
    using Change = std::function<void(Rig&, ExpectedIds&)>;
    const std::vector<std::pair<uint32_t, Change>> cases = {
        {kBlockVersion, [](Rig& r, ExpectedIds&) { r.B.Version = 0x40000000; }},
        {kBlockVersion, [](Rig& r, ExpectedIds&) { r.B.Version = 0x70000000; }},
        {kBlockVersion, [](Rig& r, ExpectedIds&) { r.B.Version = 0xFFFFFFFF; }},
        {kBlockMap, [](Rig& r, ExpectedIds&) { r.Io.FailArbiter = true; }},
        {kBlockMap, [](Rig& r, ExpectedIds&) { r.Io.FailChannel = true; }},
        {kBlockNoApid, [](Rig& r, ExpectedIds&) { r.B.Map[161] = 0; }},
        {kBlockNoApid, [](Rig& r, ExpectedIds&) { r.B.Map[162] = 0; }},
        {kBlockNoApid, [](Rig& r, ExpectedIds&) { r.B.Map[40] = 0; }},
        {kBlockOwner, [](Rig& r, ExpectedIds&) { r.B.Owner[161] = 1; }},
        {kBlockOwner, [](Rig& r, ExpectedIds&) { r.B.Owner[162] = 4; }},
        {kBlockOwner, [](Rig& r, ExpectedIds&) { r.B.Owner[161] = 3; }},
        {kBlockAmbiguous, [](Rig& r, ExpectedIds&) { r.B.Map[41] = 0x3F0u << 8; r.B.Owner[41] = 0; }},
        {kBlockAmbiguous, [](Rig& r, ExpectedIds&) { r.B.Map[41] = 0x3F2u << 8; r.B.Owner[41] = 1; }},
        {kBlockRead, [](Rig& r, ExpectedIds&) { r.B.FailReads = 4; }},
        {kBlockRead, [](Rig& r, ExpectedIds&) { r.B.HangReads = true; }},
        {kBlockCfgId, [](Rig& r, ExpectedIds&) { r.B.Regs[0][5] = 0x09; }},
        {kBlockCfgId, [](Rig& r, ExpectedIds&) { r.B.Regs[0][4] = 0x10; }},
        {kBlockPtnId, [](Rig& r, ExpectedIds&) { r.B.Regs[1][5] ^= 1; }},
        {kBlockPtnId, [](Rig& r, ExpectedIds& e) { r.B.Regs[1][4] = r.B.Regs[1][5] = 0; e.Pattern = 0; }},
        {kBlockBoostId, [](Rig& r, ExpectedIds&) { r.B.Regs[2][4] ^= 1; }},
        {kBlockBoostId, [](Rig& r, ExpectedIds& e) { r.B.Regs[2][4] = r.B.Regs[2][5] = 0xFF; e.Boost = 0xFFFF; }},
        {kBlockBadOverride, [](Rig&, ExpectedIds& e) { e.Pattern = 0; }},
        {kBlockBadOverride, [](Rig&, ExpectedIds& e) { e.Boost = 0; }},
        {kBlockRevision, [](Rig& r, ExpectedIds&) { r.B.Regs[0][1] = 3; }},
        {kBlockRevision, [](Rig& r, ExpectedIds&) { r.B.Regs[1][1] = 0; }},
        {kBlockRevision, [](Rig& r, ExpectedIds&) { r.B.Regs[2][1] = 1; }},
        {kBlockBoostFollow, [](Rig& r, ExpectedIds&) { r.B.Regs[2][0x41] = 0x7F; }},
    };
    for (const auto& c : cases) {
        Rig r;
        ExpectedIds ids = kIds;
        r.B.WritesForbidden = true;
        c.second(r, ids);
        const uint32_t blocked = r.Hw.Probe(ids, nullptr);
        CHECK((blocked & c.first) != 0 && r.Hw.Blocked() == blocked);
        CHECK(r.Hw.Play(Direct(10), ids) == HwError::Gate && r.Hw.Play(Preset(0), ids) == HwError::Gate);
        CHECK(!r.Hw.StopAlways(ids) && r.Hw.LastError() == HwError::Gate);
        CHECK(!r.Hw.Armed() && r.B.SpmiWrites == 0);
        r.Hw.Kill();                                        // not even the backstop
        CHECK(r.B.SpmiWrites == 0);
    }
    // Whoever owns the boost converter: it is never written.
    for (uint32_t ee = 0; ee < 6; ++ee) {
        Rig o;
        o.B.Owner[40] = ee;
        CHECK(o.Play(Preset(0)) == HwError::None && o.Hw.Finish() && o.B.Idle());
    }
    // The first play probes by itself.
    Rig r;
    CHECK(r.Play(Preset(1)) == HwError::None && r.B.MotorOn());
    CHECK(r.Hw.Finish());
    // The owner changes later: noticed before the next play.
    for (int change = 0; change < 5; ++change) {
        Rig s;
        CHECK(s.Play(Preset(0)) == HwError::None && s.Hw.Finish());
        ExpectedIds ids = kIds;
        if (change == 0) s.B.Owner[162] = 1;
        if (change == 1) s.B.Version = 0x60000000;
        if (change == 2) { s.B.Map[300] = s.B.Map[161]; s.B.Owner[300] = 0; s.B.Map[161] = 0; }
        if (change == 3) ids.Boost = 0;
        if (change == 4) { s.B.Map[41] = s.B.Map[40]; s.B.Map[40] = 0; }
        s.B.WritesForbidden = true;
        CHECK(s.Hw.Play(Preset(0), ids) == HwError::Gate && s.Hw.Blocked() != 0);
    }
    Rig p;
    p.Hw.PowerDown();
    CHECK(p.Play(Preset(0)) == HwError::NotPowered && p.B.MmioReads == 0);
}

static void DirectPlay()
{
    Rig r;
    CHECK(r.Play(Direct(300, 50)) == HwError::None);
    CHECK(r.B.MotorOn() && r.B.StartPlay == 0x89 && r.B.StartVmaxMv == 1250);
    CHECK(r.B.Regs[1][0x26] == 128);                        // 50 %
    CHECK(r.B.Regs[0][0x5C] == 0x04 && r.B.Regs[0][0x5D] == 0xB4);              // 5880 us * 1.024 / 5 us = 1204
    CHECK((r.B.Regs[0][0x63] & 0x80) != 0 && (r.B.Regs[0][0x63] & 0x7F) == 0x19);
    CHECK(r.B.Regs[0][0x49] == 0xE1 && r.B.Regs[0][0x50] == 0x71 && r.B.Regs[0][0x72] == 0xA4);
    CHECK((r.Last(1, 0x70) == std::vector<uint8_t>{0xFF, 0x3F, 0x1F, 0, 0, 0, 0, 0}));
    CHECK(r.Last(0, 0x66) == std::vector<uint8_t>{7});
    r.B.Advance(300000);
    const size_t before = r.B.Log.size();
    CHECK(r.Hw.Finish() && !r.Hw.Armed() && r.B.Idle());
    CHECK(r.B.Log[before].Reg == 0x4C && r.B.Log[before].Data[0] == 0x09);      // brakes first
    CHECK(r.B.Regs[0][0x68] == 0x50);
    CHECK(!r.Wrote(0, 0x46));                               // on since the boot, and it stays on
    CHECK(r.Hw.Finish() && r.Hw.Stop());                    // nothing more to do
    CHECK(r.Play(Direct(1, 1)) == HwError::None && r.B.Regs[1][0x26] == 3);
    CHECK(r.Hw.Stop() && r.B.Idle());
    CHECK(r.Play(Direct(2000)) == HwError::None && r.B.Regs[1][0x26] == 255);
    CHECK(r.Hw.Stop());

    Plan p;
    CHECK(MakeDirect(0, 50, &p) == PlanError::Duration && MakeDirect(2001, 50, &p) == PlanError::Duration);
    CHECK(MakeDirect(100, 0, &p) == PlanError::Parameter && MakeDirect(100, 101, &p) == PlanError::Parameter);
    CHECK(MakeDirect(0xFFFFFFFF, 50, &p) == PlanError::Duration);
    // The hardware layer does not trust the plan either.
    p = Direct(100);
    p.VmaxMv = 1271;
    const uint32_t writes = r.B.SpmiWrites;
    CHECK(r.Play(p) == HwError::Limit && r.Hw.LastPlanError() == PlanError::Voltage);
    p = Direct(2000);
    ++p.DriveUs;
    CHECK(r.Play(p) == HwError::Limit && r.Hw.LastPlanError() == PlanError::Duration && r.B.SpmiWrites == writes);
}

static void Patterns()
{
    Rig r;
    CHECK(r.Play(Preset(5)) == HwError::None);              // effect_0 of the device tree, byte for byte
    CHECK(r.B.StartPlay == 0x82 && r.B.StartVmaxMv == 3600 && (r.B.Regs[0][0x63] & 0x80) == 0);
    const uint8_t stock[24] = {0, 0, 0x1F, 0, 0, 0x3F, 0, 0, 0x5F, 0, 0, 0x7F, 0, 1, 0x7F, 0, 1, 0x5F, 0, 1, 0x3F, 0, 1, 0x1F};
    CHECK(memcmp(&r.B.Regs[1][0x34], stock, 24) == 0 && r.B.Regs[1][0x30] == 4 && r.B.Regs[1][0x31] == 0xB4);
    CHECK(!r.Wrote(1, 0x70));                               // the stock effects do not brake
    const uint64_t start = r.B.Now;
    CHECK(r.Hw.Finish() && r.B.Idle() && r.B.Now - start < 2000);

    CHECK(Preset(5).DriveUs == 47040 && Preset(0).DriveUs == 5880 && Preset(1).DriveUs == 11760 && Preset(2).DriveUs == 23520);
    CHECK(Preset(3).DriveUs == 94080 && Preset(4).DriveUs == 35280);
    for (uint32_t e = 0; e < kEffectCount; ++e) {
        Rig s;
        CHECK(Preset(e).VmaxMv <= 3600 && Preset(e).VmaxMv >= 2000);
        CHECK(s.Play(Preset(e)) == HwError::None && s.B.StartVmaxMv == Preset(e).VmaxMv && s.Hw.Finish() && s.B.Idle());
    }
    CHECK(r.Play(Preset(1, 50)) == HwError::None && r.B.StartVmaxMv == 1800 && r.B.StartPlay == 0x8A && r.Hw.Stop());
    CHECK(r.Play(Preset(0, 1)) == HwError::None && r.B.StartVmaxMv == 50 && r.Hw.Stop());

    Plan p;
    CHECK(MakeEffect(11, 100, 0, &p) == PlanError::Parameter && MakeEffect(0, 0, 0, &p) == PlanError::Parameter);
    CHECK(MakeEffect(0, 101, 0, &p) == PlanError::Parameter && MakeEffect(0, 100, 9151, &p) == PlanError::Voltage);
    CHECK(MakeEffect(0, 1, 0xFFFFFFFF, &p) == PlanError::Voltage);
}

static void Fifos()
{
    Rig r;
    r.B.Regs[1][0x34] = 0x42;
    CHECK(r.Play(Fifo({1, -2, 127, -128, 5}, kRate8kHz)) == HwError::None);
    CHECK(r.B.StartPlay == 0x80 && r.B.StartVmaxMv == 3600 && (r.B.Regs[0][0x63] & 0x80) == 0);
    CHECK((r.B.Fifo == std::vector<int>{1, -2, 127, -128, 5, 0, 0, 0}) && r.B.FifoTransfers == 2);
    CHECK(r.B.Regs[1][0x24] == 0x58 && r.B.Regs[1][0x2A] == 0x70);
    CHECK(r.Hw.Finish() && r.B.Idle() && r.B.Regs[1][0x24] == 0x50);
    CHECK(r.Last(0, 0x46) == std::vector<uint8_t>{0x80});   // off and on again before the samples

    Rig v1;                                                 // 9 bits, the low byte first
    v1.B.Regs[0][1] = v1.B.Regs[1][1] = 1;
    v1.B.Regs[1][0x22] = 0x30;
    CHECK(v1.Play(Fifo({1, -2, 127, -128}, kTDiv4)) == HwError::None);
    CHECK((v1.B.Fifo == std::vector<int>{2, -4, 254, -256}) && v1.B.Regs[1][0x22] == 0x32 && v1.B.Regs[1][0x24] == 0x50);
    CHECK(v1.Hw.Finish() && v1.B.Regs[1][0x22] == 0x30);
    const uint32_t writes = v1.B.SpmiWrites;
    CHECK(v1.Play(Fifo(std::vector<int8_t>(105, 1), kRate8kHz)) == HwError::FifoTooLong && v1.B.SpmiWrites == writes);
    CHECK(v1.Play(Fifo(std::vector<int8_t>(104, 1), kRate8kHz)) == HwError::None && v1.Hw.Stop());
    CHECK(r.Play(Fifo(std::vector<int8_t>(256, 9), kRate8kHz)) == HwError::None && r.B.Fifo.size() == 256 && r.Hw.Stop());

    Plan p;
    int8_t s[256] = {};
    CHECK(MakeFifo(s, 0, 0, 0, 100, &p) == PlanError::Parameter && MakeFifo(s, 257, 8, 0, 100, &p) == PlanError::Parameter);
    CHECK(MakeFifo(s, 1, 4, 0, 100, &p) == PlanError::Parameter && MakeFifo(s, 1, 9, 0, 100, &p) == PlanError::Parameter);
    CHECK(MakeFifo(s, 1, 8, 9151, 100, &p) == PlanError::Voltage && MakeFifo(s, 1, 8, 0, 0, &p) == PlanError::Parameter);
    CHECK(MakeFifo(s, 85, 0, 0, 100, &p) == PlanError::None && CheckLimits(p) == PlanError::None);       // 499.8 ms
    CHECK(MakeFifo(s, 86, 0, 0, 100, &p) == PlanError::None && CheckLimits(p) == PlanError::Duration);
}

static void Duty()
{
    // Above 3600 mV only up to 50 ms, and only after a rest.
    Rig r;
    CHECK(CheckLimits(Preset(5, 100, 9150)) == PlanError::None);        // 47 ms
    CHECK(CheckLimits(Preset(3, 100, 3650)) == PlanError::Duration);    // 94 ms
    CHECK(CheckLimits(Fifo(std::vector<int8_t>(8, 1), 0, 3601)) == PlanError::None);
    CHECK(CheckLimits(Fifo(std::vector<int8_t>(9, 1), 0, 3601)) == PlanError::Duration);
    CHECK(CheckLimits(Fifo(std::vector<int8_t>(9, 1), 0, 3600)) == PlanError::None);
    CHECK(r.Play(Preset(1, 100, 9150)) == HwError::None && r.B.StartVmaxMv == 9150 && r.Hw.Finish());
    const uint32_t starts = r.B.Starts;
    CHECK(r.Play(Preset(1, 100, 9150)) == HwError::Cooldown && r.B.Starts == starts && r.Hw.RetryMs() >= 150 && r.Hw.RetryMs() <= 260);
    r.B.Advance((r.Hw.RetryMs() - 2) * 1000);
    CHECK(r.Play(Preset(1, 100, 9150)) == HwError::Cooldown);
    r.B.Advance(3000);
    CHECK(r.Play(Preset(1, 100, 9150)) == HwError::None && r.Hw.Finish());
    CHECK(r.Hw.RetryMs() == 0);
    // Not a way around: replacing a boosted pulse that is still playing.
    r.B.Advance(5000000);
    CHECK(r.Play(Preset(1, 100, 9150)) == HwError::None);
    CHECK(r.Play(Preset(1, 100, 9150)) == HwError::Cooldown && r.B.MotorOn() && r.Hw.Stop());

    // Clicks as fast as somebody types are fine, a machine gun is not.
    Rig t;
    for (int i = 0; i < 300; ++i) {
        CHECK(t.Play(Preset(1)) == HwError::None && t.Hw.Finish());
        t.B.Advance(100000);
    }
    int played = 0;
    while (t.Play(Preset(2)) == HwError::None && ++played < 1000) CHECK(t.Hw.Finish());
    CHECK(played > 5 && played < 40 && t.Hw.LastError() == HwError::Cooldown);
    t.B.Advance(t.Hw.RetryMs() * 1000ull);
    CHECK(t.Play(Preset(2)) == HwError::None && t.Hw.Stop());
    // Rated voltage: no limit.
    for (int i = 0; i < 20; ++i) { CHECK(t.Play(Direct(2000)) == HwError::None); t.B.Advance(2000000); CHECK(t.Hw.Finish()); }
    // More than a cold motor may take at once: never, instead of "later".
    CHECK(t.Play(Fifo(std::vector<int8_t>(85, -128), 0)) == HwError::Limit);
    CHECK(DutyGuard::Heat(Fifo({64, -64}, kRate8kHz, 1000)) == 1000000ull * 62);
    CHECK(DutyGuard::Heat(Preset(1, 100, 1000)) == 1000000ull * 11760);
    CHECK(DutyGuard::Heat(Direct(1, 100)) == 1270ull * 1270 * 1000);
}

static void Trouble()
{
    // Somebody else is playing: hands off, until the user says stop.
    Rig f;
    f.B.Regs[0][0x46] = 0x80;
    f.B.Regs[0][0x4C] = 0x8C;
    CHECK(f.Play(Preset(0)) == HwError::ForeignPlay && f.B.SpmiWrites == 0 && !f.Hw.Armed());
    CHECK(f.Hw.StopAlways(kIds) && f.B.Idle());
    // Boost busy: gives up in time and leaves everything off.
    Rig b;
    b.B.BoostStuck = true;
    const uint64_t start = b.B.Now;
    CHECK(b.Play(Preset(0)) == HwError::BoostBusy && b.B.Dead() && b.B.Starts == 0 && b.B.Now - start < 45000);
    // 5 V clamp
    Rig c;
    c.B.Regs[2][0x70] = 1;
    CHECK(c.Play(Preset(1, 100, 9000)) == HwError::None && c.B.StartVmaxMv == 5000 && c.Hw.Stop());
    Rig c0;
    c0.B.Regs[2][0] = 0;
    c0.B.Regs[2][0xF1] = 1;
    CHECK(c0.Play(Preset(1, 100, 9000)) == HwError::None && c0.B.StartVmaxMv == 5000 && c0.Hw.Stop());
    // Short circuit
    Rig s;
    s.B.ShortOnPlay = true;
    CHECK(s.Play(Direct(1000)) == HwError::Fault && s.B.Dead() && s.B.LastOnUs < 2000 && s.Hw.LastFault() == 4 && !s.Hw.Armed());
    // FIFO still full
    Rig q;
    CHECK(q.Play(Preset(0)) == HwError::None && q.Hw.Finish());
    // A stop that does not take effect is noticed and can be tried again.
    Rig k;
    CHECK(k.Play(Direct(1000)) == HwError::None);
    k.B.FailWrites = 4;
    CHECK(!k.Hw.Stop() && k.Hw.Armed() && k.Hw.LastError() == HwError::StopFailed && k.B.MotorOn());
    k.B.FailWrites = 0;
    k.B.StickyPlay = true;                                  // accepted, but it reads back as playing
    CHECK(!k.Hw.Finish() && k.Hw.Armed() && k.B.Regs[0][0x46] == 0);           // so the module goes off
    k.B.StickyPlay = false;
    CHECK(k.Hw.Finish() && k.B.Dead() && !k.Hw.Armed());
    k.B.Advance(1000000);
    CHECK(k.Play(Direct(10)) == HwError::None && k.B.MotorOn() && k.Hw.Finish() && k.B.Idle());    // on again
    // PLAY = 0 reads back, but the converter goes on.
    Rig l;
    l.B.BoostLingers = true;
    CHECK(l.Play(Preset(1)) == HwError::None && l.Hw.Finish() && l.B.Dead() && l.Hw.LastError() == HwError::BoostStayedOn);
    // A probe during the play neither writes nor closes the gate.
    Rig p;
    CHECK(p.Play(Direct(1000)) == HwError::None);
    p.B.WritesForbidden = true;
    auto dump = std::make_unique<RegisterDump>();
    CHECK(p.Hw.Probe({0, 0}, dump.get()) == 0 && (dump->Data[kCfg][0x4C] & 0x80) != 0);
    p.B.WritesForbidden = false;
    CHECK(p.Hw.Stop() && p.B.Idle());
}

// The bus dies, or the backstop strikes, after each single transaction of a play.
static void AnyMoment()
{
    const Plan plans[] = {Direct(500), Preset(1), Fifo({1, 2, 3, 4, 5, 6}, kRate8kHz)};
    for (const Plan& plan : plans) {
        Rig dry;
        CHECK(dry.Play(plan) == HwError::None);
        const uint32_t writes = dry.B.SpmiWrites;
        for (uint32_t at = 0; at < writes; ++at) {
            Rig r;
            r.B.HangWriteAfter = static_cast<int>(at);
            CHECK(r.Play(plan) != HwError::None);
            r.B.HangWrites = false;
            CHECK(r.Hw.Stop() && !r.B.MotorOn() && (r.B.Regs[0][0x4C] & 0x80) == 0 && (r.B.Regs[0][0x68] & 1) == 0);
        }
        int transactions = 0;
        dry.Io.BetweenTransactions = nullptr;
        {
            Rig count;
            count.Io.BetweenTransactions = [&] { ++transactions; };
            CHECK(count.Play(plan) == HwError::None);
        }
        for (int at = 1; at <= transactions; ++at) {
            Rig r;
            int n = 0;
            bool killed = false, gateOpen = false;
            r.Io.BetweenTransactions = [&] {
                if (++n != at || killed) return;
                killed = true;
                gateOpen = r.Hw.Blocked() == 0;
                r.Hw.Kill();
                if (gateOpen) CHECK(!r.B.MotorOn());
            };
            const HwError error = r.Play(plan);
            CHECK(killed);
            // While the first probe was still reading, there was nothing to stop. After that nothing starts any more.
            if (gateOpen) CHECK(!r.B.MotorOn());
            else CHECK(error == HwError::None && r.B.MotorOn());
            CHECK(r.Hw.Stop() && r.B.Quiet());
            r.B.Advance(3000000);
            r.Io.BetweenTransactions = nullptr;
            CHECK(r.Play(plan) == HwError::None && r.B.MotorOn() && r.Hw.Stop() && r.B.Idle());   // works again
        }
    }
    Rig r;
    CHECK(r.Play(Direct(1000)) == HwError::None);
    r.Hw.Kill();
    CHECK(!r.B.MotorOn() && r.B.Regs[0][0x4C] == 0 && r.B.Regs[0][0x46] == 0);
    CHECK(r.Hw.Finish() && r.B.Dead());
}

int main()
{
    CHECK(EncodeVmax(9150) == 183 && EncodeVmax(3600) == 72 && EncodeVmax(1270) == 25 && EncodeVmax(99) == 1);
    CHECK(!WriteListed(kBoost, 0x46) && !WriteListed(kCfg, 0x10) && !WriteListed(kCfg, 0x4A) && !WriteListed(kPtn, 0x4C) && WriteListed(kPtn, 0x4B));
    ProbeOnlyReads();
    GateFailsClosed();
    DirectPlay();
    Patterns();
    Fifos();
    Duty();
    Trouble();
    AnyMoment();
    std::printf("haptics_test: %d checks\n", g_checks);
}

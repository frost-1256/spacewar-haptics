// SPDX-License-Identifier: MIT
//
// spmi_arb.hxx on the model of the arbiter.
#include "model_io.hxx"
using namespace epi::haptics;

struct Rig {
    Board B;
    ModelIo Io{B};
    SpmiArb<ModelIo> Arb{Io};
    Peripheral Found[kSlots];
    void Open()
    {
        Arb.Discover(Found);
        for (uint32_t slot = 0; slot < kSlots; ++slot) CHECK(Arb.OpenObserver(slot, Found[slot].Apid));
        CHECK(Arb.OpenChannel(kCfg, Found[kCfg].Apid) && Arb.OpenChannel(kPtn, Found[kPtn].Apid));
    }
    SpmiStatus Write(uint32_t slot, uint32_t reg, std::vector<uint8_t> data, bool force = false)
    {
        return Arb.Write(slot, reg, data.data(), static_cast<uint32_t>(data.size()), force, [] { return false; });
    }
};

static void Discovery()
{
    Rig r;
    CHECK(IsVersion5(r.Arb.ReadVersion()));
    CHECK(!IsVersion5(0x4FFFFFFF) && IsVersion5(0x50000000) && IsVersion5(0x5FFFFFFF) && !IsVersion5(0x60000000) && !IsVersion5(0xFFFFFFFF));
    r.Arb.Discover(r.Found);
    CHECK(r.Found[kCfg].MapEntries == 1 && r.Found[kCfg].OwnedEntries == 1 && r.Found[kCfg].Apid == 161 && r.Found[kCfg].Owner == 0);
    CHECK(r.Found[kPtn].MapEntries == 1 && r.Found[kPtn].Apid == 162);
    CHECK(r.Found[kBoost].MapEntries == 1 && r.Found[kBoost].OwnedEntries == 0 && r.Found[kBoost].Apid == 40 && r.Found[kBoost].Owner == 3);
    CHECK(r.B.MmioWrites == 0);
    std::swap(r.B.Map[40], r.B.Map[511]);                   // the last entry of the table
    r.B.Map[41] = 0x3F0u << 8;
    r.B.Owner[41] = 3;
    r.Arb.Discover(r.Found);
    CHECK(r.Found[kBoost].Apid == 511);
    CHECK(r.Found[kCfg].MapEntries == 2 && r.Found[kCfg].OwnedEntries == 1 && r.Found[kCfg].Apid == 161 && r.Found[kCfg].Owner == 0);

    std::swap(r.B.Map[41], r.B.Map[161]);                   // owned and foreign the other way round
    std::swap(r.B.Owner[41], r.B.Owner[161]);
    r.Arb.Discover(r.Found);
    CHECK(r.Found[kCfg].Apid == 41 && r.Found[kCfg].Owner == 0);
    r.B.Owner[162] = 2;
    r.B.Map[511] = 0;
    r.Arb.Discover(r.Found);
    CHECK(r.Found[kPtn].Apid == 162 && r.Found[kPtn].Owner == 2 && r.Found[kPtn].OwnedEntries == 0);
    CHECK(r.Found[kBoost].Apid == kNoApid && r.Found[kBoost].MapEntries == 0);
}

static void Transfers()
{
    Rig r;
    r.Open();
    uint8_t data[9] = {};
    CHECK(r.Arb.Read(kCfg, 0, data, 8) == SpmiStatus::Ok && data[4] == 0x15 && data[5] == 0x0A && data[3] == 5);
    for (uint32_t i = 0; i < 256; ++i) r.B.Regs[Board::BST][i] = static_cast<uint8_t>(i * 7);
    for (uint32_t n = 1; n <= 8; ++n) {                     // no byte too many
        memset(data, 0xEE, sizeof(data));
        CHECK(r.Arb.Read(kBoost, 0x80, data, n) == SpmiStatus::Ok);
        for (uint32_t i = 0; i < 9; ++i) CHECK(data[i] == (i < n ? static_cast<uint8_t>((0x80 + i) * 7) : 0xEE));
    }
    CHECK(r.Arb.Read(kCfg, 0xF8, data, 8) == SpmiStatus::Ok);
    CHECK(r.Arb.Read(kCfg, 0xF9, data, 8) == SpmiStatus::Refused && r.Arb.Read(kCfg, 0, data, 0) == SpmiStatus::Refused);
    CHECK(r.Arb.Read(kCfg, 0, data, 9) == SpmiStatus::Refused && r.Arb.Read(3, 0, data, 1) == SpmiStatus::Refused);

    CHECK(r.Write(kCfg, 0x48, {1}) == SpmiStatus::Refused && r.B.MmioWrites == r.B.SpmiReads);     // not allowed yet
    r.Arb.AllowWrites(true);
    CHECK(r.Write(kPtn, 0x70, {1, 2, 3, 4, 5, 6, 7, 8}) == SpmiStatus::Ok);
    for (uint8_t i = 0; i < 8; ++i) CHECK(r.B.Regs[Board::PTN][0x70 + i] == i + 1);
    for (uint32_t n = 1; n <= 8; ++n) {
        memset(&r.B.Regs[Board::PTN][0x34], 0xEE, 9);
        CHECK(r.Write(kPtn, 0x34, std::vector<uint8_t>(n, static_cast<uint8_t>(0x10 + n))) == SpmiStatus::Ok);
        for (uint32_t i = 0; i < 9; ++i) CHECK(r.B.Regs[Board::PTN][0x34 + i] == (i < n ? 0x10 + n : 0xEE));
    }
    CHECK(r.Write(kCfg, 0x5C, {4, 0xB4}) == SpmiStatus::Ok && r.B.Regs[Board::CFG][0x5C] == 4 && r.B.Regs[Board::CFG][0x5D] == 0xB4);
    CHECK(r.B.Log.back().Data.size() == 2);
    CHECK(r.Write(kBoost, 0x46, {0}) == SpmiStatus::Refused);
    CHECK(!r.Arb.OpenChannel(kBoost, 511));
    CHECK(!r.Arb.OpenObserver(kCfg, 512) && !r.Arb.OpenChannel(kCfg, kNoApid));
    CHECK(r.Arb.Counters().Writes == 10 && r.Io.Locked == 0);
    bool vetoed = false;
    const uint8_t zero = 0;
    CHECK(r.Arb.Write(kCfg, 0x4C, &zero, 1, false, [&] { CHECK(r.Io.Locked == 1); return vetoed = true; }) == SpmiStatus::Refused && vetoed);
}

static void Errors()
{
    Rig r;
    r.Open();
    r.Arb.AllowWrites(true);
    uint8_t data[8];
    const struct { uint32_t Bits; SpmiStatus Status; } cases[] = {{2, SpmiStatus::Failure}, {4, SpmiStatus::Denied}, {8, SpmiStatus::Dropped}};
    for (const auto& c : cases) {
        r.B.FailReads = r.B.FailWrites = c.Bits;
        memset(data, 0xEE, 8);
        CHECK(r.Arb.Read(kCfg, 0, data, 8) == c.Status && data[0] == 0xEE);
        CHECK(r.Write(kCfg, 0x48, {9}) == c.Status);
        r.B.FailReads = r.B.FailWrites = 0;
        CHECK(r.Arb.Read(kCfg, 0, data, 8) == SpmiStatus::Ok && r.Write(kCfg, 0x48, {9}) == SpmiStatus::Ok);
    }
    // Slow is fine, for ever is not.
    r.B.Latency = 900;
    CHECK(r.Arb.Read(kCfg, 0, data, 1) == SpmiStatus::Ok);
    r.B.HangReads = true;
    uint64_t start = r.B.Now;
    CHECK(r.Arb.Read(kCfg, 0, data, 1) == SpmiStatus::Timeout && r.B.Now - start <= 1100);
    CHECK(r.Io.Locked == 0);
    // The channel is still busy: no new command.
    const uint32_t commands = r.B.SpmiReads;
    CHECK(r.Arb.Read(kCfg, 0, data, 1) == SpmiStatus::Busy && r.B.SpmiReads == commands);
    CHECK(r.Arb.Read(kPtn, 0, data, 1) == SpmiStatus::Timeout);         // other channels are separate
    r.B.HangReads = false;
    for (auto& c : r.B.Channels) c.second.Hung = false;
    CHECK(r.Arb.Read(kCfg, 0, data, 1) == SpmiStatus::Ok);
    // Only the stop of the motor goes ahead anyway.
    r.B.Latency = 3;
    r.B.HangWrites = true;
    CHECK(r.Write(kCfg, 0x4C, {0}) == SpmiStatus::Timeout);
    r.B.HangWrites = false;
    uint32_t writes = r.B.SpmiWrites;
    CHECK(r.Write(kCfg, 0x4C, {0}) == SpmiStatus::Busy && r.B.SpmiWrites == writes);
    CHECK(r.Write(kCfg, 0x4C, {0}, true) == SpmiStatus::Ok && r.B.SpmiWrites == writes + 1);
    // Bits without a meaning are no error.
    r.B.JunkStatus = 0x101;
    CHECK(r.Arb.Read(kCfg, 0, data, 1) == SpmiStatus::Ok);
    // A dead bus reads as all ones.
    r.B.JunkStatus = 0xFFFFFFFF;
    writes = r.B.MmioWrites;
    CHECK(r.Arb.Read(kCfg, 0, data, 1) == SpmiStatus::BadStatus && r.Write(kCfg, 0x4C, {0}) == SpmiStatus::BadStatus);
    CHECK(r.B.MmioWrites == writes);
}

int main()
{
    CHECK(Command(kOpExtReadLong, 0x46, 1) == 0x08000460 && Command(kOpExtWriteLong, 0x4C, 8) == 0x000004C7);
    Discovery();
    Transfers();
    Errors();
    std::printf("spmi_test: %d checks\n", g_checks);
}

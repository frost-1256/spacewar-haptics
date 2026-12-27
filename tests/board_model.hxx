// SPDX-License-Identifier: MIT
//
// The PMIC arbiter (version 5) and the haptics block of the PM8350B at their physical addresses.
// The numbers here are written out again on purpose: they must not come from the code under test.
// Everything that the driver must never do fails right here.
#pragma once
#include "check.hxx"
#include <cstdint>
#include <cstring>
#include <map>
#include <utility>
#include <vector>

struct Board {
    static constexpr uint64_t kCore = 0x0C440000, kCnfg = 0x0C40A000, kObs = 0x0E600000, kChn = 0x0C600000;
    enum { CFG, PTN, BST };

    uint64_t Now = 1000000;
    uint32_t Version = 0x50020000;
    uint32_t Map[512] = {}, Owner[512] = {};
    uint8_t Regs[3][256] = {};
    // Behaviour
    uint32_t Latency = 3;                                   // us until DONE
    uint32_t FailReads = 0, FailWrites = 0;                 // status bits of the next commands, 0: fine
    bool HangReads = false, HangWrites = false;
    int HangWriteAfter = -1;                                // counts down with every write
    uint32_t JunkStatus = 0;
    bool BoostStuck = false, BoostLingers = false, StickyPlay = false, ShortOnPlay = false, WritesForbidden = false;
    // What happened
    uint32_t MmioReads = 0, MmioWrites = 0, SpmiReads = 0, SpmiWrites = 0, Starts = 0;
    struct Entry { int Slot; uint32_t Reg; std::vector<uint8_t> Data; };
    std::vector<Entry> Log;
    std::vector<int> Fifo;
    uint32_t FifoTransfers = 0;
    int V1Low = -1;
    uint64_t OnSince = 0, LastOnUs = 0;
    uint32_t StartVmaxMv = 0;
    uint8_t StartPlay = 0;

    struct Channel { uint32_t Reg[8] = {}; uint64_t DoneAt = 0; uint32_t Result = 0; bool Hung = false; };
    std::map<uint64_t, Channel> Channels;

    Board()
    {
        // Neighbours, among them HAP_CFG for another EE, and an unused entry.
        for (uint32_t i = 0; i < 300; ++i) { Map[i] = (0x100 + i) << 8; Owner[i] = i % 4; }
        Map[7] = 0;
        Map[8] = 0xBF0u << 8;             Owner[8] = 0;     // slave 11, the same low bits
        // From here on as read from the phone.
        Map[161] = 0x3F0u << 8 | 1u << 24; Owner[161] = 0;
        Map[162] = 0x3F1u << 8;           Owner[162] = 0;
        Map[40] = 0x3F2u << 8;            Owner[40] = 3;
        const uint8_t cfg[] = {0x00, 0x02, 0x00, 0x05, 0x15, 0x0A, 0x00, 0x00};
        memcpy(Regs[CFG], cfg, 8);
        const uint8_t ptn[] = {0x00, 0x02, 0x00, 0x00, 0x15, 0x0B, 0x00, 0x00};
        memcpy(Regs[PTN], ptn, 8);
        const uint8_t bst[] = {0x01, 0x00, 0x00, 0x00, 0x31, 0x01, 0x00, 0x00};
        memcpy(Regs[BST], bst, 8);
        Regs[CFG][0x46] = 0x80;
        Regs[CFG][0x48] = 0x1C;
        Regs[CFG][0x4C] = 0x01;
        Regs[CFG][0x4E] = 0xE0;
        Regs[CFG][0x5C] = Regs[PTN][0x30] = 0x04;
        Regs[CFG][0x5D] = Regs[PTN][0x31] = 0x77;
        Regs[PTN][0x26] = 0xFF;
        // Bits that nobody may change: not from the phone.
        Regs[CFG][0x49] = 0xF3;
        Regs[CFG][0x50] = 0x30;
        Regs[CFG][0x63] = 0x99;
        Regs[CFG][0x68] = 0x50;
        Regs[CFG][0x72] = 0xA8;
        Regs[PTN][0x24] = 0x50;
        Regs[PTN][0x2A] = 0x77;
        Regs[BST][0x41] = 0xE0;
    }

    bool MotorOn() const { return (Regs[CFG][0x46] & 0x80) != 0 && (Regs[CFG][0x4C] & 0x80) != 0; }
    // After a normal stop, and after an emergency: EN_CTL.
    bool Idle() const { return Regs[CFG][0x46] == 0x80 && Quiet(); }
    bool Dead() const { return Regs[CFG][0x46] == 0 && Quiet(); }
    bool Quiet() const { return Regs[CFG][0x4C] == 0 && (Regs[CFG][0x68] & 1) == 0 && Regs[PTN][0x26] == 0; }
    bool BoostOn() const { return BoostStuck || MotorOn() || (BoostLingers && Starts != 0 && Regs[CFG][0x46] != 0); }
    void Advance(uint64_t us) { Now += us; }

    // MMIO --------------------------------------------------------------------------------------
    uint32_t Read32(uint64_t pa)
    {
        ++MmioReads;
        CHECK(pa % 4 == 0);
        if (pa >= kCore && pa < kCore + 0x1100) {
            const uint32_t off = static_cast<uint32_t>(pa - kCore);
            if (off == 0) return Version;
            CHECK(off >= 0x900);
            CHECK(Version >> 28 == 5);                      // the map of another version is somewhere else
            return Map[(off - 0x900) / 4];
        }
        if (pa >= kCnfg && pa < kCnfg + 0x1000) {
            const uint32_t off = static_cast<uint32_t>(pa - kCnfg);
            CHECK(off >= 0x700 && off < 0x700 + 512 * 4);
            return 0xABCD0 << 4 | Owner[(off - 0x700) / 4];
        }
        Channel& c = Channels[Base(pa)];
        const uint32_t reg = static_cast<uint32_t>(pa & 0x7F);
        CHECK(reg < 0x20);
        if (reg == 0x08) {
            if (JunkStatus) return JunkStatus;
            return c.Hung || Now < c.DoneAt ? 0 : c.Result;
        }
        return c.Reg[reg / 4];
    }
    void Write32(uint64_t pa, uint32_t value)
    {
        ++MmioWrites;
        CHECK(pa % 4 == 0);
        Channel& c = Channels[Base(pa)];
        const uint32_t reg = static_cast<uint32_t>(pa & 0x7F);
        CHECK(reg == 0 || reg == 0x10 || reg == 0x14);
        c.Reg[reg / 4] = value;
        if (reg != 0) return;
        CHECK(c.Hung || Now >= c.DoneAt);                   // no command while the last one is running
        Execute(c, pa >= kObs, SlotOf(pa), value);
    }

private:
    static uint64_t Base(uint64_t pa)
    {
        if (pa >= kObs && pa < kObs + 0x10000) return pa & ~0x7Full;    // window of EE 0
        CHECK(pa >= kChn && pa < kChn + 0x2000000);
        CHECK((pa & 0xFFFF) < 0x20);
        return pa & ~0xFFFFull;
    }
    int SlotOf(uint64_t pa) const
    {
        const bool observer = pa >= kObs;
        const uint32_t apid = static_cast<uint32_t>(observer ? (pa - kObs) / 0x80 : (pa - kChn) / 0x10000);
        CHECK(apid < 512);
        const uint32_t ppid = Map[apid] >> 8 & 0xFFF;
        CHECK(ppid >= 0x3F0 && ppid <= 0x3F2);              // nobody else's channel
        if (!observer) CHECK(Owner[apid] == 0);
        return static_cast<int>(ppid - 0x3F0);
    }
    void Execute(Channel& c, bool observer, int slot, uint32_t command)
    {
        const uint32_t opcode = command >> 27, reg = command >> 4 & 0xFF, bytes = (command & 7) + 1;
        CHECK((command & 0x07FFF008) == 0);
        CHECK(reg + bytes <= 256);
        c.DoneAt = Now + Latency;
        c.Hung = false;
        if (observer) {
            CHECK(opcode == 1);                             // a read, whatever else happens
            ++SpmiReads;
            c.Hung = HangReads;
            c.Result = 1 | FailReads;
            if (c.Result != 1 || c.Hung) return;
            uint8_t data[8] = {};
            for (uint32_t i = 0; i < bytes; ++i) data[i] = Get(slot, reg + i);
            memcpy(&c.Reg[6], data, 8);
            return;
        }
        CHECK(opcode == 0);
        CHECK(!WritesForbidden);
        CHECK(slot != BST);
        ++SpmiWrites;
        if (HangWriteAfter >= 0 && HangWriteAfter-- == 0) HangWrites = true;
        c.Hung = HangWrites;
        c.Result = 1 | FailWrites;
        if (c.Result != 1 || c.Hung) return;
        uint8_t data[8];
        memcpy(data, &c.Reg[4], 8);
        Log.push_back({slot, reg, std::vector<uint8_t>(data, data + bytes)});
        if (slot == PTN && reg >= 0x20 && reg <= 0x23 && Regs[PTN][1] == 2) {
            CHECK(reg == 0x20 && bytes == 4);
            ++FifoTransfers;
            for (uint32_t i = 0; i < 4; ++i) Fifo.push_back(static_cast<int8_t>(data[i]));
            CHECK(Fifo.size() <= 640);
            return;
        }
        for (uint32_t i = 0; i < bytes; ++i) Put(slot, reg + i, data[i]);
    }
    uint8_t Get(int slot, uint32_t reg)
    {
        if (slot == CFG && (reg == 0x09 || reg == 0x0A) && Regs[CFG][0x70] == 5) {
            const size_t fill = Fifo.size();
            if (Regs[PTN][1] == 1) return reg == 0x09 ? static_cast<uint8_t>(fill) : 0;
            CHECK(Regs[CFG][0x71] == 0x80);
            return static_cast<uint8_t>(reg == 0x09 ? fill >> 8 | 0x40 : fill);
        }
        if (slot == BST && reg == 0x46) return BoostOn() ? 0x80 : 0;
        if (slot == BST && reg == 0x0B) return BoostOn() ? 1 : 0;
        return Regs[slot][reg];
    }
    void Put(int slot, uint32_t reg, uint8_t value)
    {
        const bool before = MotorOn();
        if (slot == PTN && Regs[PTN][1] == 1 && reg == 0x21) V1Low = value;
        if (slot == PTN && Regs[PTN][1] == 1 && reg == 0x20) {
            CHECK(V1Low >= 0);
            const int sample = (value & 1) << 8 | V1Low;
            Fifo.push_back(sample >= 256 ? sample - 512 : sample);
            CHECK(Fifo.size() <= 104);
            V1Low = -1;
        }
        if (slot == CFG && reg == 0x4C && StickyPlay && (value & 0x80) == 0) value |= Regs[CFG][0x4C] & 0x80;
        if (slot == CFG && reg == 0x66) { Regs[CFG][0x0C] &= static_cast<uint8_t>(~value); return; }
        Regs[slot][reg] = value;
        if (slot == CFG && reg == 0x46 && (value & 0x80) == 0) Fifo.clear();
        if (!before && MotorOn()) Started();
        if (before && !MotorOn()) LastOnUs = Now - OnSince;
    }
    void Started()
    {
        ++Starts;
        OnSince = Now;
        StartPlay = Regs[CFG][0x4C];
        StartVmaxMv = Regs[CFG][0x48] * 50u;
        const uint32_t source = StartPlay & 7;
        CHECK(source <= 2);
        CHECK(StartVmaxMv >= 50 && StartVmaxMv <= (source == 1 ? 1270u : 9150u));
        CHECK(!BoostStuck);
        CHECK((Regs[CFG][0x68] & 1) == 1);
        CHECK((Regs[CFG][0x49] & 0x13) == 1);
        if (ShortOnPlay) Regs[CFG][0x0C] |= 4;
    }
};

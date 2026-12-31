// SPDX-License-Identifier: MIT
//
// Qualcomm SPMI PMIC arbiter, version 5: the register map, APID discovery and single transactions.
// See PM8350B_HAPTICS_SPEC.md, section 1.
//
// Io maps nothing but the pages it is asked for:
//   uint32_t Core32(offset), Cnfg32(offset)
//   bool MapObserver(slot, apid), bool MapChannel(slot, apid)
//   uint32_t Obs32(slot, reg), void ObsWrite32(slot, reg, value)
//   uint32_t Chan32(slot, reg), void ChanWrite32(slot, reg, value)
//   void Lock(), void Unlock()      one transaction, also from the watchdog at DISPATCH_LEVEL
//   void StallUs(us)
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "haptics_soc_profile.hxx"

namespace epi {
namespace haptics {

// Physical addresses from the active SoC profile (SM7325: qcom,spmi@c440000).
inline constexpr uint64_t kCorePhys = kActiveHapticsSocProfile.spmiCorePhys;
inline constexpr uint64_t kChnlsPhys = kActiveHapticsSocProfile.spmiChnlsPhys;
inline constexpr uint64_t kObsrvrPhys = kActiveHapticsSocProfile.spmiObsrvrPhys;
inline constexpr uint64_t kCnfgPhys = kActiveHapticsSocProfile.spmiCnfgPhys;
inline constexpr uint32_t kCoreSize = kActiveHapticsSocProfile.spmiCoreSize;
inline constexpr uint32_t kChnlsSize = kActiveHapticsSocProfile.spmiChnlsSize;
inline constexpr uint32_t kObsrvrSize = kActiveHapticsSocProfile.spmiObsrvrSize;
inline constexpr uint32_t kEe = kActiveHapticsSocProfile.spmiAppsEe;                          // qcom,ee: the application processor

inline constexpr uint32_t kCoreVersion = 0x000;
inline constexpr uint32_t kCoreApidMap = 0x900;             // + 4 * APID
inline constexpr uint32_t kCnfgOwner = 0x700;               // + 4 * APID
inline constexpr uint32_t kMaxApids = (kCoreSize - kCoreApidMap) / 4;
static_assert(kMaxApids == 512, "APID map");

constexpr bool IsVersion5(uint32_t version) { return version >> 28 == kActiveHapticsSocProfile.spmiArbVersionMajor; }
constexpr uint32_t MapPpid(uint32_t word) { return word >> 8 & 0xFFF; }
constexpr uint32_t OwnerEe(uint32_t word) { return word & 7; }
constexpr uint32_t ObserverOffset(uint32_t apid) { return kEe * 0x10000 + apid * 0x80; }
constexpr uint32_t ChannelOffset(uint32_t apid) { return apid * 0x10000; }

// Registers of a channel, the same in obsrvr and chnls.
enum ChannelReg : uint32_t { kRegCmd = 0x00, kRegStatus = 0x08, kRegWdata0 = 0x10, kRegWdata1 = 0x14, kRegRdata0 = 0x18, kRegRdata1 = 0x1C };
inline constexpr uint32_t kStatusDone = 1, kStatusFailure = 2, kStatusDenied = 4, kStatusDropped = 8;
inline constexpr uint32_t kStatusDead = 0xFFFFFFFF;        // nothing answers
enum Opcode : uint32_t { kOpExtWriteLong = 0, kOpExtReadLong = 1 };
inline constexpr uint32_t kMaxTransfer = 8;
inline constexpr uint32_t kPollLimitUs = kActiveHapticsSocProfile.spmiPollLimitUs;

constexpr uint32_t Command(Opcode opcode, uint32_t reg, uint32_t bytes)
{
    return static_cast<uint32_t>(opcode) << 27 | (reg & 0xFF) << 4 | ((bytes - 1) & 7);
}

enum class SpmiStatus : uint32_t { Ok, Refused, NotMapped, Busy, Timeout, Failure, Denied, Dropped, BadStatus };

// The three peripherals of the haptics block on PMIC slave 3.
enum Slot : uint32_t { kCfg, kPtn, kBoost, kSlots };
inline constexpr uint32_t kPpid[kSlots] = {
    kActiveHapticsSocProfile.ppidCfg,
    kActiveHapticsSocProfile.ppidPtn,
    kActiveHapticsSocProfile.ppidBoost,
};

struct Peripheral {
    uint32_t MapEntries;        // APIDs that lead to this peripheral
    uint32_t OwnedEntries;      // of these, the ones that EE 0 may write
    uint32_t Apid;              // the owned one if there is one, otherwise the first
    uint32_t Owner;             // EE of Apid
};
inline constexpr uint32_t kNoApid = 0xFFFFFFFF;

struct SpmiCounters { uint32_t Reads, Writes, Errors; };

template <class Io>
class SpmiArb {
public:
    explicit SpmiArb(Io& io) : io_(io) {}

    uint32_t ReadVersion() { return io_.Core32(kCoreVersion); }

    // Only reads core and cnfg. The caller has checked the version.
    void Discover(Peripheral (&found)[kSlots])
    {
        for (Peripheral& p : found) p = {0, 0, kNoApid, kNoApid};
        for (uint32_t apid = 0; apid < kMaxApids; ++apid) {
            const uint32_t word = io_.Core32(kCoreApidMap + 4 * apid);
            if (word == 0 || word == 0xFFFFFFFF) continue;
            for (uint32_t slot = 0; slot < kSlots; ++slot) {
                if (MapPpid(word) != kPpid[slot]) continue;
                Peripheral& p = found[slot];
                const uint32_t owner = OwnerEe(io_.Cnfg32(kCnfgOwner + 4 * apid));
                ++p.MapEntries;
                if (owner == kEe) ++p.OwnedEntries;
                if (p.Apid == kNoApid || (owner == kEe && p.Owner != kEe)) {
                    p.Apid = apid;
                    p.Owner = owner;
                }
            }
        }
    }

    bool OpenObserver(uint32_t slot, uint32_t apid)
    {
        obsStuck_[slot] = false;
        return apid < kMaxApids && io_.MapObserver(slot, apid);
    }
    // The boost peripheral is only ever read, so its write channel is never mapped.
    bool OpenChannel(uint32_t slot, uint32_t apid)
    {
        chanStuck_[slot] = false;
        return slot != kBoost && apid < kMaxApids && io_.MapChannel(slot, apid);
    }

    // Writes need this. It is taken away as soon as anything about the arbiter is not as expected.
    void AllowWrites(bool allow) { allowed_ = allow; }
    bool WritesAllowed() const { return allowed_; }

    // An SPMI read. The command goes to the observer channel, which cannot write to the PMIC.
    SpmiStatus Read(uint32_t slot, uint32_t reg, uint8_t* data, uint32_t bytes)
    {
        if (slot >= kSlots || !Fits(reg, bytes)) return SpmiStatus::Refused;
        io_.Lock();
        SpmiStatus status = Settle(slot, false, false);
        if (status == SpmiStatus::Ok) {
            io_.ObsWrite32(slot, kRegCmd, Command(kOpExtReadLong, reg, bytes));
            status = Wait(slot, false);
        }
        if (status == SpmiStatus::Ok) {
            Unpack(io_.Obs32(slot, kRegRdata0), data, bytes < 4 ? bytes : 4);
            if (bytes > 4) Unpack(io_.Obs32(slot, kRegRdata1), data + 4, bytes - 4);
        }
        ++counters_.Reads;
        if (status != SpmiStatus::Ok) ++counters_.Errors;
        io_.Unlock();
        return status;
    }

    // An SPMI write through the channel of an owned APID. veto runs under the bus lock, just before
    // the transaction. force: also try when an earlier transaction never finished (stopping the motor).
    template <class Veto>
    SpmiStatus Write(uint32_t slot, uint32_t reg, const uint8_t* data, uint32_t bytes, bool force, Veto veto)
    {
        if (slot >= kBoost || !Fits(reg, bytes)) return SpmiStatus::Refused;
        io_.Lock();
        SpmiStatus status = allowed_ && !veto() ? Settle(slot, true, force) : SpmiStatus::Refused;
        if (status == SpmiStatus::Ok) {
            io_.ChanWrite32(slot, kRegWdata0, Pack(data, bytes < 4 ? bytes : 4));
            if (bytes > 4) io_.ChanWrite32(slot, kRegWdata1, Pack(data + 4, bytes - 4));
            io_.ChanWrite32(slot, kRegCmd, Command(kOpExtWriteLong, reg, bytes));
            status = Wait(slot, true);
            ++counters_.Writes;
        }
        if (status != SpmiStatus::Ok) ++counters_.Errors;
        io_.Unlock();
        return status;
    }

    const SpmiCounters& Counters() const { return counters_; }

private:
    static bool Fits(uint32_t reg, uint32_t bytes) { return bytes >= 1 && bytes <= kMaxTransfer && reg <= 0xFF && reg + bytes <= 0x100; }
    static uint32_t Pack(const uint8_t* data, uint32_t bytes)
    {
        uint32_t word = 0;
        for (uint32_t i = 0; i < bytes; ++i) word |= static_cast<uint32_t>(data[i]) << 8 * i;
        return word;
    }
    static void Unpack(uint32_t word, uint8_t* data, uint32_t bytes)
    {
        for (uint32_t i = 0; i < bytes; ++i) data[i] = static_cast<uint8_t>(word >> 8 * i);
    }
    uint32_t Status(uint32_t slot, bool channel) { return channel ? io_.Chan32(slot, kRegStatus) : io_.Obs32(slot, kRegStatus); }

    // The arbiter has no busy bit. A channel is idle unless our last command on it never reported DONE.
    SpmiStatus Settle(uint32_t slot, bool channel, bool force)
    {
        const uint32_t raw = Status(slot, channel);
        if (raw == kStatusDead) return SpmiStatus::BadStatus;
        bool& stuck = channel ? chanStuck_[slot] : obsStuck_[slot];
        if (!stuck || (raw & kStatusDone) != 0 || Wait(slot, channel) != SpmiStatus::Timeout || force) {
            stuck = false;
            return SpmiStatus::Ok;
        }
        return SpmiStatus::Busy;
    }
    SpmiStatus Wait(uint32_t slot, bool channel)
    {
        for (uint32_t us = 0; us <= kPollLimitUs; ++us) {
            const uint32_t raw = Status(slot, channel);
            if (raw == kStatusDead) return SpmiStatus::BadStatus;
            if ((raw & kStatusDone) != 0) {
                if ((raw & kStatusDenied) != 0) return SpmiStatus::Denied;
                if ((raw & kStatusFailure) != 0) return SpmiStatus::Failure;
                if ((raw & kStatusDropped) != 0) return SpmiStatus::Dropped;
                return SpmiStatus::Ok;
            }
            io_.StallUs(1);
        }
        (channel ? chanStuck_ : obsStuck_)[slot] = true;
        return SpmiStatus::Timeout;
    }

    Io& io_;
    bool allowed_ = false;
    bool obsStuck_[kSlots] = {}, chanStuck_[kSlots] = {};
    SpmiCounters counters_ = {};
};

} // namespace haptics
} // namespace epi

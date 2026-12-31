// SPDX-License-Identifier: MIT
//
// The PM8350B haptics block: the read-only probe, the write gate, play and stop.
//
// Nothing is written to the PMIC before a probe has found all three peripherals as expected.
// Everything except Kill() is called at PASSIVE_LEVEL under one lock. Kill() is the backstop
// of the watchdog: it may interrupt anything between two bus transactions.
//
// Io: see spmi_arb.hxx, and in addition
//   bool MapArbiter()               core and cnfg, for reading
//   void SleepUs(us), uint64_t NowUs()
//   uint32_t Exchange(volatile uint32_t*, value)
#pragma once
#include "play_plan.hxx"

namespace epi {
namespace haptics {

enum class HwError : uint32_t {
    None, NotPowered, Map, Gate, Bus, BoostBusy, ForeignPlay, FifoNotEmpty, FifoTooLong, Fault, StopFailed, Limit, Cooldown, Killed,
    BoostStayedOn
};

// Why the gate is closed. The numbers are part of the interface.
enum GateBlock : uint32_t {
    kBlockNotProbed = 0x0001,
    kBlockMap = 0x0002,
    kBlockVersion = 0x0004,
    kBlockNoApid = 0x0008,
    kBlockOwner = 0x0010,
    kBlockAmbiguous = 0x0020,
    kBlockRead = 0x0040,
    kBlockCfgId = 0x0080,
    kBlockPtnId = 0x0100,
    kBlockBoostId = 0x0200,
    kBlockBadOverride = 0x0400,
    kBlockRevision = 0x0800,
    kBlockBoostFollow = 0x1000,
};

// Type << 8 | subtype of HAP_PTN and HAP_BOOST. 0: not usable, closes the gate.
struct ExpectedIds { uint16_t Pattern = kPtnId, Boost = kBoostId; };

struct RegisterDump {
    uint32_t Valid[kSlots];                 // bit n: registers 8n..8n+7 were read
    uint8_t Data[kSlots][256];
};

template <class Io>
class HapticsHw {
public:
    explicit HapticsHw(Io& io) : io_(io), arb_(io) {}

    // A new D0 period. Forgets everything that was found; no hardware access.
    void PowerUp()
    {
        powered_ = true;
        CloseGate(kBlockNotProbed);
    }
    void PowerDown()
    {
        CloseGate(kBlockNotProbed);
        powered_ = false;
        armed_ = false;                     // whatever could be done has been done
    }

    // Reads only. dump may be null.
    uint32_t Probe(const ExpectedIds& expected, RegisterDump* dump)
    {
        // While the motor runs, the gate stays as it is: it is needed to stop.
        if (armed_) {
            if (dump) Dump(dump);
            return blocked_;
        }
        uint32_t blocked = Inspect(expected);
        if (dump) Dump(dump);
        if (blocked == 0 && !(arb_.OpenChannel(kCfg, found_[kCfg].Apid) && arb_.OpenChannel(kPtn, found_[kPtn].Apid))) blocked = kBlockMap;
        CloseGate(blocked);
        arb_.AllowWrites(blocked == 0);
        return blocked;
    }

    // The limits, without hardware access. What is playing is not disturbed.
    HwError Check(const Plan& plan)
    {
        if (!powered_) return Fail(HwError::NotPowered);
        planError_ = CheckLimits(plan);
        if (planError_ != PlanError::None) return Fail(HwError::Limit);
        waitUs_ = duty_.WaitUs(plan, io_.NowUs());
        if (waitUs_ == 0) return HwError::None;
        planError_ = waitUs_ == ~0ull ? PlanError::Voltage : PlanError::Cooldown;
        return Fail(planError_ == PlanError::Voltage ? HwError::Limit : HwError::Cooldown);
    }

    // Starts the motor. The caller arms the backstop before and the stop timer after this call.
    HwError Play(const Plan& plan, const ExpectedIds& expected)
    {
        const HwError check = Check(plan);
        if (check != HwError::None) return check;
        if (armed_ && !Stop()) return error_;
        const HwError gate = CheckGate(expected);
        if (gate != HwError::None) return Fail(gate);
        (void)io_.Exchange(&killed_, 0);
        HwError error = Prepare(plan);
        if (error == HwError::None) error = Fire(plan);
        if (error != HwError::None) {
            (void)Stop();
            return Fail(error);
        }
        startUs_ = io_.NowUs();
        duty_.Charge(plan, startUs_);
        ++plays_;
        // A shorted motor shows at once.
        io_.SleepUs(kFaultCheckUs);
        uint8_t fault = 0;
        if (!Get(kCfg, cfg::kFaultStatus, &fault) || (fault & cfg::kFaultShort) != 0) {
            fault_ = fault;
            (void)Stop(true);
            return Fail(HwError::Fault);
        }
        fault_ = fault;
        error_ = HwError::None;
        return HwError::None;
    }

    // The time is up: ends the drive, lets the hardware brake, then stops for good.
    bool Finish()
    {
        if (!armed_) return true;
        if (brake_ && !IsKilled() && Put(kCfg, cfg::kSpmiPlay, static_cast<uint8_t>(source_ | cfg::kBrakeEnable), true)) io_.SleepUs(kBrakeUs);
        return Stop();
    }

    // Off at once: PLAY = 0, read back, and the boost converter has to go to standby. EN_CTL stays on
    // as the firmware leaves it, because Android expects that after a warm reboot. It is only switched off
    // in an emergency, or if PLAY = 0 does not have its effect; the next play switches it on again.
    bool Stop(bool emergency = false)
    {
        if (!armed_) return true;
        uint8_t fault = 0;
        if (Get(kCfg, cfg::kFaultStatus, &fault) && fault != 0) fault_ = fault;
        bool off = false;
        for (uint32_t attempt = 0; attempt < kStopAttempts && !off; ++attempt) {
            const bool play = Put(kCfg, cfg::kSpmiPlay, 0, true);
            uint8_t playNow = 0xFF;
            off = play && Get(kCfg, cfg::kSpmiPlay, &playNow) && (playNow & cfg::kPlayEnable) == 0;
            if (emergency || !off) off = Disable() && off;
        }
        if (!off) {
            (void)Fail(HwError::StopFailed);
            return false;
        }
        if (!emergency && WaitBoostIdle() != HwError::None) {
            (void)Disable();
            (void)Fail(HwError::BoostStayedOn);
        }
        // The motor is off. The rest only leaves the block tidy.
        (void)Update(kCfg, cfg::kVsetCfg, cfg::kForceVregReady, 0);
        (void)Put(kPtn, ptn::kDirectPlay, 0, false);
        if (source_ == kSrcFifo) (void)Update(kPtn, RateReg(), ptn::kRateMask, kT);
        armed_ = false;
        return true;
    }

    // Asked for by the user: also stops what another program or an earlier driver left running.
    bool StopAlways(const ExpectedIds& expected)
    {
        if (!powered_) return Fail(HwError::NotPowered) == HwError::None;
        if (!armed_) {
            const HwError gate = CheckGate(expected);
            if (gate != HwError::None) return Fail(gate) == HwError::None;
            source_ = kSrcDirect;
            armed_ = true;
        }
        error_ = HwError::None;
        return Stop();
    }

    // Backstop, up to DISPATCH_LEVEL, without the lock of the other functions. After this no PLAY
    // gets through until the next Play().
    void Kill()
    {
        (void)io_.Exchange(&killed_, 1);
        const uint8_t zero = 0;
        for (uint32_t attempt = 0; attempt < kStopAttempts; ++attempt) {
            const bool play = arb_.Write(kCfg, cfg::kSpmiPlay, &zero, 1, true, [] { return false; }) == SpmiStatus::Ok;
            const bool enable = arb_.Write(kCfg, cfg::kEnCtl, &zero, 1, true, [] { return false; }) == SpmiStatus::Ok;
            if (play && enable) return;
        }
    }

    bool Powered() const { return powered_; }
    bool Armed() const { return armed_; }
    uint32_t Blocked() const { return blocked_; }
    uint32_t Version() const { return version_; }
    const Peripheral& Found(uint32_t slot) const { return found_[slot]; }
    uint16_t Id(uint32_t slot) const { return ids_[slot]; }
    uint16_t Revision(uint32_t slot) const { return revisions_[slot]; }
    HwError LastError() const { return error_; }
    PlanError LastPlanError() const { return planError_; }
    SpmiStatus LastBusError() const { return busError_; }
    uint32_t LastBusRegister() const { return busRegister_; }
    uint32_t LastFault() const { return fault_; }
    uint32_t Plays() const { return plays_; }
    uint64_t StartUs() const { return startUs_; }
    uint32_t RetryMs() const
    {
        if (waitUs_ == 0) return 0;
        const uint64_t ms = waitUs_ / 1000 + 1;
        return ms > 0xFFFFFFFF ? 0xFFFFFFFF : static_cast<uint32_t>(ms);
    }
    const SpmiCounters& BusCounters() const { return arb_.Counters(); }

private:
    static constexpr uint32_t kFaultCheckUs = kActiveHapticsSocProfile.faultCheckUs;
    static constexpr uint32_t kStopAttempts = kActiveHapticsSocProfile.stopAttempts;
    static constexpr uint32_t kEnableDelayUs = kActiveHapticsSocProfile.enableDelayUs;
    static constexpr uint32_t kBoostWaitUs = kActiveHapticsSocProfile.boostWaitUs;
    static constexpr uint32_t kBoostPollUs = kActiveHapticsSocProfile.boostPollUs;

    HwError Fail(HwError error) { return error_ = error; }
    void CloseGate(uint32_t blocked)
    {
        blocked_ = blocked;
        arb_.AllowWrites(false);
    }
    bool IsKilled() { return killed_ != 0; }

    // Bus access ------------------------------------------------------------------------------
    bool Note(SpmiStatus status, uint32_t slot, uint32_t reg)
    {
        if (status == SpmiStatus::Ok) return true;
        busError_ = status;
        busRegister_ = 0xF000 + slot * 0x100 + reg;
        return false;
    }
    bool GetN(uint32_t slot, uint32_t reg, uint8_t* data, uint32_t bytes) { return Note(arb_.Read(slot, reg, data, bytes), slot, reg); }
    bool Get(uint32_t slot, uint32_t reg, uint8_t* value) { return GetN(slot, reg, value, 1); }
    bool PutN(uint32_t slot, uint32_t reg, const uint8_t* data, uint32_t bytes, bool force)
    {
        for (uint32_t i = 0; i < bytes; ++i)
            if (!WriteListed(slot, reg + i)) return Note(SpmiStatus::Refused, slot, reg + i);
        // Nothing that could make the motor move passes once the backstop has fired.
        const bool drives = slot == kCfg && ((reg == cfg::kSpmiPlay && (*data & cfg::kPlayEnable) != 0) || (reg == cfg::kEnCtl && *data != 0));
        return Note(arb_.Write(slot, reg, data, bytes, force, [&] { return drives && killed_ != 0; }), slot, reg);
    }
    bool Put(uint32_t slot, uint32_t reg, uint8_t value, bool force = false) { return PutN(slot, reg, &value, 1, force); }
    bool Update(uint32_t slot, uint32_t reg, uint8_t mask, uint8_t value)
    {
        uint8_t now = 0;
        if (!Get(slot, reg, &now)) return false;
        const uint8_t wanted = static_cast<uint8_t>((now & ~mask) | value);
        return wanted == now || Put(slot, reg, wanted);
    }

    bool Disable()
    {
        uint8_t now = 0xFF;
        return Put(kCfg, cfg::kEnCtl, 0, true) && Get(kCfg, cfg::kEnCtl, &now) && (now & cfg::kEnable) == 0;
    }

    // Gate ------------------------------------------------------------------------------------
    uint32_t Inspect(const ExpectedIds& expected)
    {
        version_ = 0;
        for (uint32_t slot = 0; slot < kSlots; ++slot) {
            found_[slot] = {0, 0, kNoApid, kNoApid};
            ids_[slot] = revisions_[slot] = 0;
            readable_[slot] = false;
        }
        if (!powered_) return kBlockNotProbed;
        if (!io_.MapArbiter()) return kBlockMap;
        version_ = arb_.ReadVersion();
        if (!IsVersion5(version_)) return kBlockVersion;
        arb_.Discover(found_);
        uint32_t blocked = Ownership(found_);
        for (uint32_t slot = 0; slot < kSlots; ++slot) {
            if (found_[slot].Apid == kNoApid) continue;
            if (!arb_.OpenObserver(slot, found_[slot].Apid)) {
                blocked |= kBlockMap;
                continue;
            }
            uint8_t head[8];
            if (!GetN(slot, 0, head, 8)) {
                blocked |= kBlockRead;
                continue;
            }
            readable_[slot] = true;
            ids_[slot] = static_cast<uint16_t>(head[kRegType] << 8 | head[kRegSubtype]);
            revisions_[slot] = static_cast<uint16_t>(head[kRegRevision2] << 8 | head[kRegRevision1]);
        }
        if (ids_[kCfg] != kCfgId) blocked |= kBlockCfgId;
        blocked |= CompareId(ids_[kPtn], expected.Pattern, kBlockPtnId);
        blocked |= CompareId(ids_[kBoost], expected.Boost, kBlockBoostId);
        const uint32_t cfgRev = revisions_[kCfg] >> 8, ptnRev = revisions_[kPtn] >> 8;
        if (cfgRev < 1 || cfgRev > 2 || ptnRev < 1 || ptnRev > 2 || revisions_[kBoost] > 1) blocked |= kBlockRevision;
        // The boost converter has to follow HAP_CFG by itself, because this driver never writes to it.
        uint8_t follow = 0;
        if (!readable_[kBoost] || !Get(kBoost, boost::kHwFollow, &follow)) blocked |= kBlockRead;
        else if ((follow & boost::kFollowEnable) == 0) blocked |= kBlockBoostFollow;
        return blocked;
    }
    static uint32_t CompareId(uint16_t id, uint16_t expected, uint32_t mismatch)
    {
        const uint32_t type = id >> 8;
        if (type == 0 || type == 0xFF) return mismatch;             // nothing answered
        if (expected == 0) return kBlockBadOverride;
        return id == expected ? 0 : mismatch;
    }
    // HAP_CFG and HAP_PTN are written, so EE 0 has to own them. HAP_BOOST is only read, which any EE may
    // do; on the phone it belongs to EE 3.
    static uint32_t Ownership(const Peripheral (&found)[kSlots])
    {
        uint32_t blocked = 0;
        for (uint32_t slot = 0; slot < kSlots; ++slot) {
            const Peripheral& p = found[slot];
            if (p.MapEntries == 0) blocked |= kBlockNoApid;
            else if (slot == kBoost) blocked |= p.MapEntries > 1 ? static_cast<uint32_t>(kBlockAmbiguous) : 0u;
            else if (p.OwnedEntries == 0) blocked |= kBlockOwner;
            else if (p.OwnedEntries > 1) blocked |= kBlockAmbiguous;
        }
        return blocked;
    }
    // Before every play: the whole probe once, after that the ownership again and again.
    HwError CheckGate(const ExpectedIds& expected)
    {
        if (blocked_ != 0) return Probe(expected, nullptr) == 0 ? HwError::None : HwError::Gate;
        if (ids_[kPtn] != expected.Pattern || ids_[kBoost] != expected.Boost) {
            CloseGate(kBlockBadOverride);
            return HwError::Gate;
        }
        Peripheral now[kSlots];
        uint32_t blocked = IsVersion5(arb_.ReadVersion()) ? 0u : static_cast<uint32_t>(kBlockVersion);
        if (blocked == 0) {
            arb_.Discover(now);
            blocked = Ownership(now);
            for (uint32_t slot = 0; slot < kSlots; ++slot)
                if (blocked == 0 && now[slot].Apid != found_[slot].Apid) blocked = kBlockOwner;
        }
        if (blocked == 0) return HwError::None;
        CloseGate(blocked);
        return HwError::Gate;
    }
    void Dump(RegisterDump* dump)
    {
        *dump = {};
        for (uint32_t slot = 0; slot < kSlots; ++slot) {
            if (!readable_[slot]) continue;
            for (uint32_t block = 0; block < 32; ++block)
                if (arb_.Read(slot, block * 8, dump->Data[slot] + block * 8, 8) == SpmiStatus::Ok) dump->Valid[slot] |= 1u << block;
        }
    }

    // Play ------------------------------------------------------------------------------------
    bool PatternV1() const { return revisions_[kPtn] >> 8 == 1; }
    uint32_t RateReg() const { return PatternV1() ? ptn::kV1Rate : ptn::kV2Rate; }

    HwError Prepare(const Plan& plan)
    {
        if (plan.Src == kSrcFifo && plan.FifoCount > (PatternV1() ? ptn::kV1Depth : ptn::kV2Depth)) return HwError::FifoTooLong;
        uint8_t play = 0;
        if (!Get(kCfg, cfg::kSpmiPlay, &play)) return HwError::Bus;
        if ((play & cfg::kPlayEnable) != 0) return HwError::ForeignPlay;
        uint32_t vmax = plan.VmaxMv;
        uint8_t clamp = 0;
        if (!Get(kBoost, revisions_[kBoost] == 0 ? boost::kV0Clamp : boost::kV1Clamp, &clamp)) return HwError::Bus;
        if ((clamp & boost::kClamp5V) != 0 && vmax > kActiveHapticsSocProfile.clampVmaxMv) vmax = kActiveHapticsSocProfile.clampVmaxMv;

        // From here on something may have to be undone.
        source_ = plan.Src;
        brake_ = plan.Brake;
        armed_ = true;
        uint8_t enable = 0;
        if (!Put(kCfg, cfg::kVmax, EncodeVmax(vmax)) || !Get(kCfg, cfg::kEnCtl, &enable)) return HwError::Bus;
        // Normally on already. Off and on again empties the FIFO.
        if (plan.Src == kSrcFifo || (enable & cfg::kEnable) == 0) {
            io_.SleepUs(kEnableDelayUs);
            if (!Put(kCfg, cfg::kEnCtl, 0)) return HwError::Bus;
            io_.SleepUs(kEnableDelayUs);
            if (!Put(kCfg, cfg::kEnCtl, cfg::kEnable)) return HwError::Bus;
            io_.SleepUs(kEnableDelayUs);
        }
        if (!Update(kCfg, cfg::kDrvWfSel, cfg::kDrvWfMask, cfg::kDrvWfSine) ||
            !Update(kCfg, cfg::kBrakeMode, cfg::kBrakeModeMask, cfg::kBrakeClosedLoopSine) ||
            !Update(kCfg, cfg::kCalEn, cfg::kCalRcMask, cfg::kCalRcAuto) ||
            !Update(kCfg, cfg::kAutoresCfg, cfg::kAutoresEnable, plan.Autores ? cfg::kAutoresEnable : 0) ||
            !PutPeriod(kCfg, cfg::kTlraOlHigh)) return HwError::Bus;
        if (plan.Brake && !PutN(kPtn, ptn::kBrakeAmp, kBrakePattern, 8, false)) return HwError::Bus;
        if (plan.Src == kSrcDirect) return Put(kPtn, ptn::kDirectPlay, plan.Amplitude) ? HwError::None : HwError::Bus;
        if (plan.Src == kSrcPattern1) return PutPattern(plan) ? HwError::None : HwError::Bus;
        return PutFifo(plan);
    }
    bool PutPeriod(uint32_t slot, uint32_t reg)
    {
        const uint32_t period = EncodePeriod(kLraPeriodUs, true);
        const uint8_t bytes[2] = {static_cast<uint8_t>(period >> 8), static_cast<uint8_t>(period)};
        return PutN(slot, reg, bytes, 2, false);
    }
    bool PutPattern(const Plan& plan)
    {
        uint8_t bytes[24];
        for (uint32_t i = 0; i < 8; ++i) {
            bytes[3 * i] = plan.Samples[i].Period & 7;
            bytes[3 * i + 1] = static_cast<uint8_t>(plan.Samples[i].Amplitude >> 8 & 1);
            bytes[3 * i + 2] = static_cast<uint8_t>(plan.Samples[i].Amplitude);
        }
        return PutPeriod(kPtn, ptn::kPattern1Tlra) && PutN(kPtn, ptn::kPattern1, bytes, 8, false) &&
               PutN(kPtn, ptn::kPattern1 + 8, bytes + 8, 8, false) && PutN(kPtn, ptn::kPattern1 + 16, bytes + 16, 8, false);
    }
    HwError PutFifo(const Plan& plan)
    {
        const bool v1 = PatternV1();
        if (!Update(kPtn, RateReg(), ptn::kRateMask, plan.FifoRate)) return HwError::Bus;
        uint32_t fill = 0;
        if (!GetFill(&fill)) return HwError::Bus;
        if (fill != 0) return HwError::FifoNotEmpty;
        if (v1) {
            for (uint32_t i = 0; i < plan.FifoCount; ++i) {         // 9 bits, the low byte first
                const uint8_t sample = static_cast<uint8_t>(plan.Fifo[i]);
                if (!Put(kPtn, ptn::kV1DinLsb, static_cast<uint8_t>(sample << 1)) || !Put(kPtn, ptn::kV1DinMsb, sample >> 7)) return HwError::Bus;
            }
        } else {
            for (uint32_t i = 0; i < plan.FifoCount; i += 4) {      // always four bytes in one transfer
                uint8_t four[4] = {};
                for (uint32_t k = 0; k < 4 && i + k < plan.FifoCount; ++k) four[k] = static_cast<uint8_t>(plan.Fifo[i + k]);
                if (!PutN(kPtn, ptn::kV2Din, four, 4, false)) return HwError::Bus;
            }
        }
        return Update(kPtn, v1 ? ptn::kV1Empty : ptn::kV2Empty, ptn::kEmptyMask, 0) ? HwError::None : HwError::Bus;
    }
    bool GetFill(uint32_t* fill)
    {
        uint8_t data[2] = {};
        if (revisions_[kCfg] >> 8 != 1 && !Put(kCfg, cfg::kModStatusXt, 0x80)) return false;
        if (!Put(kCfg, cfg::kModStatusSel, 5) || !GetN(kCfg, cfg::kStatusMsb, data, 2)) return false;
        *fill = PatternV1() ? data[0] & 0x7Fu : (data[0] & 3u) << 8 | data[1];
        return true;
    }
    HwError WaitBoostIdle()
    {
        const uint64_t begin = io_.NowUs();
        for (;;) {
            uint8_t vreg = 0, status = 0;
            if (!Get(kBoost, boost::kVregEnable, &vreg) || !Get(kBoost, boost::kStatus4, &status)) return HwError::Bus;
            const bool ready = (vreg & boost::kVregOn) == 0 && (status & boost::kStatus4Busy) == 0;
            if (ready) return HwError::None;
            if (io_.NowUs() - begin > kBoostWaitUs) return HwError::BoostBusy;
            io_.SleepUs(kBoostPollUs);
        }
    }
    HwError Fire(const Plan& plan)
    {
        // The converter has to be in standby, or the drive starts in the middle of its transition.
        const HwError boost = WaitBoostIdle();
        if (boost != HwError::None) return boost;
        if (!Put(kCfg, cfg::kFaultClear, cfg::kFaultClearAll) || !Update(kCfg, cfg::kVsetCfg, cfg::kForceVregReady, cfg::kForceVregReady)) return HwError::Bus;
        const uint8_t play = static_cast<uint8_t>(cfg::kPlayEnable | (plan.Brake ? cfg::kBrakeEnable : 0) | plan.Src);
        if (Put(kCfg, cfg::kSpmiPlay, play)) return HwError::None;
        return IsKilled() ? HwError::Killed : HwError::Bus;
    }

    Io& io_;
    SpmiArb<Io> arb_;
    DutyGuard duty_;
    bool powered_ = false;
    bool armed_ = false;                    // the block may be switched on
    bool brake_ = false;
    Source source_ = kSrcDirect;
    volatile uint32_t killed_ = 0;
    uint32_t blocked_ = kBlockNotProbed;
    uint32_t version_ = 0;
    Peripheral found_[kSlots] = {{0, 0, kNoApid, kNoApid}, {0, 0, kNoApid, kNoApid}, {0, 0, kNoApid, kNoApid}};
    uint16_t ids_[kSlots] = {}, revisions_[kSlots] = {};
    bool readable_[kSlots] = {};
    HwError error_ = HwError::None;
    PlanError planError_ = PlanError::None;
    SpmiStatus busError_ = SpmiStatus::Ok;
    uint32_t busRegister_ = 0, fault_ = 0, plays_ = 0;
    uint64_t waitUs_ = 0, startUs_ = 0;
};

} // namespace haptics
} // namespace epi

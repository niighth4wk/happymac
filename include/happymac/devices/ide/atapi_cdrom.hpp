// atapi_cdrom.hpp - an ide cd-rom drive (the powerbook 1400's expansion bay module)
// references: SFF-8020i rev 2.6 ("SFF"); ATA-1 X3T10 791D rev 4c; ATA/ATAPI-6 T13 1410D rev 3a; PowerBook 1400 Computer Developer Note ch. 4

#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

#include "happymac/devices/ide/ata_device.hpp"
#include "happymac/devices/scsi/scsi_bus.hpp"
#include "happymac/devices/scsi/scsi_cdrom.hpp"

namespace happymac {

// the scsi drive's disc, audio and commands behind the packet protocol, pio only
// it answers at once: seek and spindle times are not modelled
class AtapiCdRom final : public ScsiCdRom, public AtaDevice {
public:
    // no source names the apple module's mechanism, so it gives the emulator's own name
    static constexpr const char* kVendor = "HAPPYMAC";
    static constexpr const char* kProduct = "ATAPI CD-ROM";
    static constexpr const char* kRevision = "1.0 ";
    // 6x (DN table 1-1) at 176 KB/s a speed (SFF table 69)
    static constexpr unsigned kSingleSpeed = 176, kUsualSpeed = 6;

    explicit AtapiCdRom(std::string name, unsigned speed = kUsualSpeed)
        : ScsiCdRom(std::move(name), 0), maximumSpeed_(speed * kSingleSpeed) {
        setIdentity(kVendor, kProduct);
        setInstantReady(true);
        hardwareReset();
    }

    // the disc's clock and the controller's
    void attachClock(Scheduler& scheduler, Tick masterRate) {
        ScsiCdRom::attachClock(scheduler, masterRate);
        busy_.attach(scheduler, masterRate);
    }

    // status, error and interrupt reason bits (SFF ch. 7)
    static constexpr uint8_t kBsy = 0x80, kDrdy = 0x40, kDsc = 0x10, kDrq = 0x08, kCheck = 0x01;
    static constexpr uint8_t kAbort = 0x04;
    static constexpr uint8_t kReasonCommand = 0x01, kReasonToHost = 0x02;  // CoD, IO
    static constexpr uint8_t kSoftwareReset = 0x04, kInterruptsOff = 0x02;
    static constexpr uint8_t kDriveBit = 0x10;
    static constexpr uint8_t kSignatureLow = 0x14, kSignatureHigh = 0xEB;
    static constexpr uint8_t kExecuteDiagnostic = 0x90;
    static constexpr size_t kPacketBytes = 12;

    // packets run, and the latest with how each ended: 0, or the sense key and code
    unsigned long long packets() const { return packets_; }
    struct RecentPacket { std::vector<uint8_t> cdb; uint8_t key = 0, code = 0; };
    const std::deque<RecentPacket>& recentPackets() const { return recentPackets_; }

    // --- the cable ---
    void onInterrupt(std::function<void(bool)> f) override { interruptChanged_ = std::move(f); updateInterrupt(); }
    void setResetLine(bool asserted) override {
        if (asserted == resetHeld_) return;
        resetHeld_ = asserted;
        if (!asserted) hardwareReset();
        updateInterrupt();
    }

    bool readRegister(bool controlBlock, unsigned da, uint8_t& value) override {
        if (resetHeld_) return false;
        // a lone packet drive answers for drive 1 with 00h, so no signature shows there (ATA/ATAPI-6 9.16.1)
        if (!selected()) {
            value = 0;
            return !controlBlock || da == kStatusDa - 1u;
        }
        if (controlBlock) {
            if (da != kStatusDa - 1u) return false;
            value = taskStatus_;
            return true;
        }
        switch (da) {
            case 0: {
                uint16_t w;
                if (!readData(w)) return false;
                value = uint8_t(w);
                return true;
            }
            case 1: value = error_; return true;
            case 2: value = reason_; return true;
            case 3: value = sectorNumber_; return true;
            case 4: value = countLow_; return true;
            case 5: value = countHigh_; return true;
            case 6: value = driveSelect_; return true;
            default:
                value = taskStatus_;
                pending_ = false;
                updateInterrupt();
                return true;
        }
    }

    void writeRegister(bool controlBlock, unsigned da, uint8_t value) override {
        if (resetHeld_) return;
        if (controlBlock) {
            if (da == kStatusDa - 1u) writeControl(value);
            return;
        }
        switch (da) {
            case 0: writeData(value); return;
            case 1: features_ = value; return;
            case 2: reason_ = value; return;
            case 3: sectorNumber_ = value; return;
            case 4: countLow_ = value; return;
            case 5: countHigh_ = value; return;
            case 6: driveSelect_ = value; updateInterrupt(); return;
            default:
                // the absent drive's commands are ignored, but the diagnostic is both drives' (9.16.1)
                if (selected() || value == kExecuteDiagnostic) ataCommand(value);
                return;
        }
    }

    bool readData(uint16_t& word) override {
        if (resetHeld_ || state_ != State::ToHost) return false;
        word = data_[at_];
        // an odd last byte leaves the lane's other half undefined
        if (at_ + 1 < data_.size()) word = uint16_t(word | (data_[at_ + 1] << 8));
        at_ += 2;
        if (at_ >= blockEnd_) {
            if (packetData_) later([this] { nextBlockIn(); });
            else nextBlockIn();
        }
        return true;
    }
    void writeData(uint16_t word) override {
        if (resetHeld_ || (state_ != State::Packet && state_ != State::FromHost)) return;
        data_.push_back(uint8_t(word));
        data_.push_back(uint8_t(word >> 8));
        if (state_ == State::Packet) {
            if (data_.size() >= kPacketBytes) later([this] { runPacket(); });
        } else if (data_.size() >= blockEnd_) {
            later([this] { parametersDone(); });
        }
    }

private:
    static constexpr unsigned kStatusDa = 7;
    enum class State { Idle, Packet, ToHost, FromHost };
    enum Opcode : uint8_t {
        kRequestSense = 0x03, kRead10 = 0x28, kInquiry = 0x12, kReadCdMsf = 0xB9, kModeSelect10 = 0x55,
        kModeSense10 = 0x5A, kStopPlay = 0x4E, kRead12 = 0xA8, kSetSpeed = 0xBB, kMechanismStatus = 0xBD, kReadCd = 0xBE,
    };
    static constexpr uint8_t kKeyNotReady = 0x02, kKeyIllegal = 0x05;
    static constexpr uint8_t kAscParameterLength = 0x1A, kAscOpcode = 0x20, kAscAddress = 0x21, kAscPacketField = 0x24,
                             kAscParameterField = 0x26, kAscSaving = 0x39, kAscNoDisc = 0x3A, kAscTrackMode = 0x64;
    static constexpr uint8_t kCapabilitiesPage = 0x2A, kDevicePage = 0x0D, kAllPages = 0x3F;

    bool selected() const { return !(driveSelect_ & kDriveBit); }
    void updateInterrupt() {
        const bool now = pending_ && selected() && !resetHeld_ && !(control_ & kInterruptsOff);
        if (now == line_) return;
        line_ = now;
        if (interruptChanged_) interruptChanged_(now);
    }
    void raise() { pending_ = true; updateInterrupt(); }
    // BSY while the controller works
    void later(std::function<void()> act) {
        state_ = State::Idle;
        taskStatus_ = kBsy;
        busy_.after(std::move(act));
    }

    // --- resets ---
    // the task file that says atapi (SFF 6.1.1, 6.3)
    void loadSignature() {
        reason_ = sectorNumber_ = 0x01;
        countLow_ = kSignatureLow;
        countHigh_ = kSignatureHigh;
    }
    void toSignature(bool keepDrive) {
        busy_.cancel();
        loadSignature();
        error_ = 0x01;  // diagnostics passed
        taskStatus_ = 0;  // DRDY stays clear until the first atapi command
        if (!keepDrive) driveSelect_ = 0;
        state_ = State::Idle;
        pending_ = false;
        updateInterrupt();
    }
    void hardwareReset() {
        ScsiCdRom::reset();
        control_ = features_ = 0;
        speed_ = maximumSpeed_;
        toSignature(false);
    }
    void writeControl(uint8_t value) {
        const bool was = control_ & kSoftwareReset;
        control_ = value;
        if ((value & kSoftwareReset) && !was) {
            busy_.cancel();
            taskStatus_ = kBsy;
            state_ = State::Idle;
            pending_ = false;
        } else if (was && !(value & kSoftwareReset)) {
            toSignature(false);  // modes and a play go on (SFF 6.3)
        }
        updateInterrupt();
    }

    // --- task file commands (SFF table 2) ---
    void ataCommand(uint8_t code) {
        if ((control_ & kSoftwareReset) || (code != 0x08 && (taskStatus_ & kBsy))) return;
        pending_ = false;
        updateInterrupt();
        state_ = State::Idle;
        if (code == 0x08 || code == 0xA0) return act(code);  // the packet's DRQ within 50 us (word 0)
        later([this, code] { act(code); });
    }
    void act(uint8_t code) {
        switch (code) {
            case 0x08:  // atapi soft reset, no interrupt
                ScsiCdRom::reset();
                toSignature(true);
                return;
            case 0xA0:
                error_ = 0;
                data_.clear();
                state_ = State::Packet;
                reason_ = kReasonCommand;
                taskStatus_ = kDrdy | kDsc | kDrq;
                return;
            case 0xA1: return identify();
            case kExecuteDiagnostic:
                toSignature(false);
                raise();
                return;
            case 0xE0: case 0xE1: case 0xE2: case 0xE3: case 0xE6:  // standby, idle, sleep
            case 0xE5:
                if (code == 0xE5) reason_ = 0xFF;
                error_ = 0;
                taskStatus_ = kDrdy | kDsc;
                raise();
                return;
            case 0xEF:  // set features: pio modes 0 to 2 only
                if (features_ == 0x03 && (reason_ & 0xF8) == 0) {
                    error_ = 0;
                    taskStatus_ = kDrdy | kDsc;
                    raise();
                    return;
                }
                break;
            case 0x20: case 0x21: case 0xEC:  // aborted, showing the signature (SFF 5.18.3)
                loadSignature();
                break;
            default: break;
        }
        error_ = kAbort;
        taskStatus_ = kDrdy | kDsc | kCheck;
        raise();
    }
    void identify() {
        data_.assign(512, 0);
        const auto word = [this](size_t n, uint16_t v) {
            data_[2 * n] = uint8_t(v);
            data_[2 * n + 1] = uint8_t(v >> 8);
        };
        // ascii fields are byte-swapped
        const auto text = [this](size_t n, size_t words, const std::string& s) {
            for (size_t i = 0; i < 2 * words; ++i) data_[(2 * n + i) ^ 1u] = uint8_t(i < s.size() ? s[i] : ' ');
        };
        word(0, 0x85C0);  // atapi, cd-rom, removable, DRQ at once, 12 bytes
        text(10, 10, "");
        text(23, 4, kRevision);
        text(27, 20, std::string(kVendor) + " " + kProduct);
        word(49, 0x0200);  // lba, no dma
        error_ = 0;
        // one block of 512, whatever the count registers ask
        at_ = 0;
        blockEnd_ = 512;
        packetData_ = false;
        state_ = State::ToHost;
        reason_ = kReasonToHost;
        taskStatus_ = kDrdy | kDsc | kDrq;
        raise();
    }

    // --- packets (SFF 5.8, 5.10) ---
    size_t hostLimit() const {
        size_t n = size_t(countHigh_) << 8 | countLow_;
        if (n == 0 || n == 0xFFFF) n = 0xFFFE;
        return n == 1 ? n : n & ~size_t(1);  // odd only on the last
    }
    void nextBlockIn() {
        if (at_ >= data_.size()) {
            if (packetData_) return complete();
            state_ = State::Idle;
            taskStatus_ = kDrdy | kDsc;
            return;
        }
        const size_t n = std::min(limit_, data_.size() - at_);
        blockEnd_ = at_ + n;
        countLow_ = uint8_t(n);
        countHigh_ = uint8_t(n >> 8);
        reason_ = kReasonToHost;
        taskStatus_ = kDrdy | kDsc | kDrq;
        state_ = State::ToHost;
        raise();
    }
    // the end: CoD and IO, DRQ clear, the sense key in the error register
    void complete() {
        state_ = State::Idle;
        if (status_ != 0 && !recentPackets_.empty()) {
            recentPackets_.back().key = senseKey_;
            recentPackets_.back().code = senseCode_;
        }
        reason_ = kReasonCommand | kReasonToHost;
        const bool check = status_ != 0;
        error_ = check ? uint8_t(senseKey_ << 4 | (senseKey_ == kKeyIllegal ? kAbort : 0)) : uint8_t(0);
        taskStatus_ = uint8_t(kDrdy | kDsc | (check ? kCheck : 0));
        raise();
    }
    void runPacket() {
        ++packets_;
        limit_ = hostLimit();
        command_.assign(data_.begin(), data_.begin() + kPacketBytes);
        status_ = 0;
        transfer_.clear();
        const std::vector<uint8_t> packet = command_;
        const uint8_t op = packet[0];
        recentPackets_.push_back({packet});
        if (recentPackets_.size() > kRecentCommands) recentPackets_.pop_front();
        if (op == kModeSelect10 && !takeAttention()) {
            const size_t n = size_t(packet[7]) << 8 | packet[8];
            data_.clear();
            if (n == 0) return complete();
            blockEnd_ = n;
            countLow_ = uint8_t(n);
            countHigh_ = uint8_t(n >> 8);
            reason_ = 0;
            taskStatus_ = kDrdy | kDsc | kDrq;
            state_ = State::FromHost;
            raise();
            return;
        }
        if (op != kModeSelect10) runCommand(packet);
        data_ = std::move(transfer_);
        transfer_.clear();
        at_ = 0;
        packetData_ = true;
        if (status_ != 0) data_.clear();
        nextBlockIn();
    }

    // a command the scsi drive has: run it there, off any cable
    void scsi(const std::vector<uint8_t>& cdb) {
        command_ = cdb;
        ScsiCdRom::execute(noCable_);
        enterPhase(noCable_, Phase::BusFree);
    }
    // a pending unit attention goes out first
    bool takeAttention() {
        scsi(std::vector<uint8_t>(kPacketBytes, 0));  // test unit ready
        if (status_ != 0 && senseKey_ == kKeyNotReady) status_ = 0;
        return status_ != 0;
    }
    bool ready() {
        scsi(std::vector<uint8_t>(kPacketBytes, 0));
        return status_ == 0;
    }
    void clip(size_t n) { if (transfer_.size() > n) transfer_.resize(n); }

    void runCommand(const std::vector<uint8_t>& p) {
        const size_t allocated = size_t(p[7]) << 8 | p[8];
        switch (p[0]) {
            // scsi's, not in atapi's table 37
            case 0x01: case 0x08: case 0x0B: case 0x15: case 0x16: case 0x17: case 0x1A: case 0x1C: case 0x1D:
            case 0x48:
                if (!takeAttention()) fail(kKeyIllegal, kAscOpcode);
                return;
            case kInquiry:
                scsi(p);
                // no ansi version; atapi 2, response format 1 (SFF 10.8.1.1)
                if (transfer_.size() > 2) transfer_[2] = 0;
                if (transfer_.size() > 3) transfer_[3] = 0x21;
                return;
            case kModeSense10:
                if (!takeAttention()) modeSense(p[2], allocated);
                return;
            case kRead12: {
                const size_t count = size_t(p[6]) << 24 | size_t(p[7]) << 16 | size_t(p[8]) << 8 | p[9];
                if (!ready()) return;
                const size_t lba = address(p, 2);
                if (lba + count > disc().leadOut()) return fail(kKeyIllegal, kAscAddress);
                return readUser(uint32_t(lba), count);
            }
            case kReadCd: case kReadCdMsf: return readCd(p);
            case kStopPlay:
                if (ready()) stop();
                return;
            case kSetSpeed: {
                if (takeAttention()) return;
                const unsigned wanted = unsigned(p[2]) << 8 | p[3];
                if (wanted < kSingleSpeed) return fail(kKeyIllegal, kAscPacketField);
                speed_ = std::min(wanted / kSingleSpeed * kSingleSpeed, maximumSpeed_);
                return;
            }
            case kMechanismStatus: {
                if (takeAttention()) return;
                const size_t n = size_t(p[8]) << 8 | p[9];
                if (n == 0) return;
                if (n < 8) return fail(kKeyIllegal, kAscParameterLength);
                // not a changer: the place alone (SFF table 47)
                const uint32_t lba = opticsPosition();
                transfer_ = {0, 0, uint8_t(lba >> 16), uint8_t(lba >> 8), uint8_t(lba), 0, 0, 0};
                return;
            }
            default: scsi(p); return;
        }
    }
    static uint32_t address(const std::vector<uint8_t>& p, size_t at) {
        return uint32_t(p[at]) << 24 | uint32_t(p[at + 1]) << 16 | uint32_t(p[at + 2]) << 8 | p[at + 3];
    }
    // a read of no blocks ends a play
    void stop() {
        std::vector<uint8_t> none(kPacketBytes, 0);
        none[0] = kRead10;
        scsi(none);
    }
    void readUser(uint32_t lba, size_t count) {
        stop();
        for (size_t i = 0; i < count; ++i) {
            const uint8_t* sector = disc().userData(uint32_t(lba + i));
            if (!sector) {
                transfer_.clear();
                return fail(kKeyIllegal, kAscTrackMode);
            }
            transfer_.insert(transfer_.end(), sector, sector + kDataBlockSize);
        }
    }
    // user data and red book sectors; no headers, L-EC, C2 or sub-channel
    void readCd(const std::vector<uint8_t>& p) {
        if (!ready()) return;
        uint32_t from = 0;
        size_t count = 0;
        if (p[0] == kReadCd) {
            from = address(p, 2);
            count = size_t(p[6]) << 16 | size_t(p[7]) << 8 | p[8];
        } else {
            const auto lba = [&p](size_t at) { return (int(p[at]) * 60 + p[at + 1]) * 75 + p[at + 2] - 150; };
            const int a = lba(3), b = lba(6);
            if (a < 0 || b < a) return fail(kKeyIllegal, kAscPacketField);
            from = uint32_t(a);
            count = size_t(b - a);
        }
        if (from + count > disc().leadOut()) return fail(kKeyIllegal, kAscAddress);
        const uint8_t flags = p[9];
        const unsigned type = p[1] >> 2 & 7u;
        if (count == 0 || (flags == 0 && (p[10] & 7u) == 0)) return;
        const CdTrack* track = disc().trackAt(from);
        const bool audio = track && track->audio;
        // an audio sector is all user data
        if (!(flags & 0x10) || (flags & 0x06) || (p[10] & 7u) || (!audio && (flags & 0xE8)))
            return fail(kKeyIllegal, kAscPacketField);
        if (type > 5) return fail(kKeyIllegal, kAscPacketField);
        if (audio ? type > 1 : (type != 0 && type != 2)) return fail(kKeyIllegal, kAscTrackMode);
        if (!audio) return readUser(from, count);
        stop();
        for (size_t i = 0; i < count; ++i) {
            const uint8_t* sector = disc().audioSector(uint32_t(from + i));
            if (!sector) {
                transfer_.clear();
                return fail(kKeyIllegal, kAscTrackMode);
            }
            transfer_.insert(transfer_.end(), sector, sector + kAudioSectorBytes);
        }
    }

    // --- mode pages (SFF 10.8.6) ---
    uint8_t mediumType() const {
        if (!hasMedium()) return 0x70;  // door closed, no disc
        bool data = false, audio = false;
        for (const CdTrack& t : disc().tracks()) (t.audio ? audio : data) = true;
        return data && audio ? 0x03 : audio ? 0x02 : 0x01;
    }
    static void put16(std::vector<uint8_t>& out, unsigned v) {
        out.push_back(uint8_t(v >> 8));
        out.push_back(uint8_t(v));
    }
    void modeSense(uint8_t which, size_t allocated) {
        const uint8_t page = which & 0x3F;
        const unsigned control = which >> 6;  // current, changeable, default, saved
        if (control == 3) return fail(kKeyIllegal, kAscSaving);
        std::vector<uint8_t> out(8, 0);
        out[2] = mediumType();
        const auto wants = [page](uint8_t p) { return page == p || page == kAllPages; };
        const bool changeable = control == 1;
        const ReadErrorRecovery recovery = control == 2 ? ReadErrorRecovery{} : readErrorRecovery();
        const AudioControl audio = control == 2 ? AudioControl{} : audioControl();
        if (wants(kReadErrorRecoveryPageCode)) {
            out.insert(out.end(), {kReadErrorRecoveryPageCode, kReadErrorRecoveryPageLength,
                                   uint8_t(changeable ? 0x37 : recovery.parameter),
                                   uint8_t(changeable ? 0xFF : recovery.retryCount), 0, 0, 0, 0});
        }
        if (wants(kDevicePage)) {
            // 60 seconds a minute, 75 frames a second; nothing to change
            out.insert(out.end(), {kDevicePage, 6, 0, 0, 0, uint8_t(changeable ? 0 : 60), 0, uint8_t(changeable ? 0 : 75)});
        }
        if (wants(kAudioControlPageCode)) {
            out.insert(out.end(), {kAudioControlPageCode, kAudioControlPageLength,
                                   uint8_t(changeable ? 0x02 : 0x04 | (audio.stopOnTrackCrossing ? 0x02 : 0)), 0, 0, 0});
            put16(out, changeable ? 0 : audio.blocksPerSecond);
            for (unsigned port = 0; port < kAudioPorts; ++port) {
                const bool wired = port < 2;
                out.push_back(uint8_t(changeable ? (wired ? 0x0F : 0) : audio.channel[port]));
                out.push_back(uint8_t(changeable ? (wired ? 0xFF : 0) : audio.volume[port]));
            }
        }
        if (wants(kCapabilitiesPage)) {
            out.insert(out.end(), {kCapabilitiesPage, 0x12, 0, 0});
            if (changeable) {
                out.insert(out.end(), 16, 0);
            } else {
                out.push_back(0x01);  // plays audio
                out.push_back(0x03);  // cd-da by READ CD, accurate
                out.push_back(uint8_t(0x29 | (removalPrevented() ? 0x02 : 0)));  // tray, eject, lock
                out.push_back(0x03);  // each channel's volume and mute
                put16(out, maximumSpeed_);
                put16(out, 256);  // volume levels
                put16(out, 0);    // no buffer
                put16(out, speed_);
                out.insert(out.end(), 4, 0);
            }
        }
        if (out.size() == 8) return fail(kKeyIllegal, kAscPacketField);
        const size_t length = out.size() - 2;
        out[0] = uint8_t(length >> 8);
        out[1] = uint8_t(length);
        transfer_ = std::move(out);
        clip(allocated);
    }
    void parametersDone() {
        // the 6-byte form's header in the 10-byte form's place
        std::vector<uint8_t> list(4, 0);
        const size_t end = std::min(blockEnd_, data_.size());
        bool ok = end >= 8;
        if (ok) list.insert(list.end(), data_.begin() + 8, data_.begin() + std::ptrdiff_t(end));
        for (size_t at = 4; ok && at + 2 <= list.size(); at += 2u + list[at + 1])
            ok = (list[at] & 0x3F) != kCapabilitiesPage;
        status_ = 0;
        if (!ok || !acceptModeParameters(list)) fail(kKeyIllegal, kAscParameterField);
        complete();
    }

    static constexpr size_t kAudioSectorBytes = 2352;

    ScsiBus noCable_;
    AtaBusyTimer busy_;
    std::function<void(bool)> interruptChanged_;
    bool line_ = false, pending_ = false, resetHeld_ = false;
    uint8_t taskStatus_ = 0, error_ = 0x01, features_ = 0, reason_ = 1, sectorNumber_ = 1;
    uint8_t countLow_ = 0, countHigh_ = 0, driveSelect_ = 0, control_ = 0;
    State state_ = State::Idle;
    bool packetData_ = false;
    std::vector<uint8_t> data_;
    size_t at_ = 0, blockEnd_ = 0, limit_ = 0;
    const unsigned maximumSpeed_;
    unsigned speed_ = maximumSpeed_;
    unsigned long long packets_ = 0;
    std::deque<RecentPacket> recentPackets_;
};

}  // namespace happymac

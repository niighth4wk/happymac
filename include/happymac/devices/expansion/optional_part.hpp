// optional_part.hpp - a part a board may be built without
// references: Centris 650 ROM $408047B0; PowerBook 190 ROM

#pragma once

#include <string>
#include <utility>

#include "happymac/core/bus.hpp"
#include "happymac/core/device.hpp"

namespace happymac {

// fitted: its cycles; absent: a bus error
class OptionalPart : public Device {
public:
    OptionalPart(std::string name, Device& part) : name_(std::move(name)), part_(part) {}
    const std::string& name() const override { return name_; }
    void fit(bool fitted) { fitted_ = fitted; }
    bool fitted() const { return fitted_; }
    // what the part is; unfitted, its cycles end in a bus error
    bool isIo() const override { return part_.isIo(); }  // Device::isIo
    bool isMemory() const override { return part_.isMemory(); }  // Device::isMemory
    void access(BusCycle& c, Address offset) override {
        if (fitted_) { part_.access(c, offset); return; }
        if (c.kind == AccessKind::InterruptAck) return;
        c.termination = Termination::Berr;
    }

private:
    std::string name_;
    Device& part_;
    bool fitted_ = true;
};

}  // namespace happymac
